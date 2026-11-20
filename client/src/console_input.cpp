#include "console_input.hpp"
#include "thps12/api.h"
#include "thps12/gaps.hpp"
#include <MinHook.h>
#include <Xinput.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <charconv>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string_view>
#include <windows.h>
#include <dpapi.h>
#include <sddl.h>

namespace thps12::console {
namespace detail {
Diagnostic diagnostic = nullptr;
bool keypad = false;
int keypad_index = 0;
const std::wstring keypad_chars = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 "
                                  L":./!_-@+?=,;#$%&*()[]{}<>\\'\"`~^|";
int scroll = 0;

namespace {
std::atomic<bool> open{false};
std::wstring input;
bool selected = false;
std::filesystem::path settings_file;
using unreal::utf8;
using unreal::wide;

WNDPROC original_window = nullptr;
HWND window = nullptr;
using GetPad = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
GetPad original_pad = nullptr;
std::atomic<bool> release_pad{false};
std::atomic<bool> focused{true};
bool gap_keyboard_down = false;
std::mutex input_mutex;

struct Action {
  UINT message;
  WPARAM value;
};

std::deque<Action> actions;
std::deque<std::wstring> history;
std::string password;
bool connection_settings_current = false;
std::string server = "127.0.0.1:38281", slot = "Test";
bool show_stat_markers = false, show_symbol_markers = false;
std::wstring completion_value;
std::vector<std::wstring> completions;
std::size_t completion_index = 0;
int history_index = -1;
WORD previous_buttons = 0;

void enqueue(UINT event, WPARAM value) {
  std::lock_guard<std::mutex> lock(input_mutex);
  if (event == WM_MOUSEMOVE && !actions.empty() && actions.back().message == WM_MOUSEMOVE) {
    actions.back().value = value;
    return;
  }
  if (actions.size() < 256)
    actions.push_back({event, value});
}

LRESULT CALLBACK window_hook(HWND hwnd, UINT event, WPARAM wparam, LPARAM lparam) {
  static bool gap_mouse_down = false;
  if (event == WM_KILLFOCUS) {
    focused.store(false);
    gap_mouse_down = false;
    enqueue(WM_KILLFOCUS, 0);
  }
  if (event == WM_SETFOCUS)
    focused.store(true);
  if (!focused.load())
    return CallWindowProcW(original_window, hwnd, event, wparam, lparam);
  if ((event == WM_KEYDOWN || event == WM_SYSKEYDOWN) && wparam == VK_F10) {
    if (lparam & (1LL << 30))
      return 0;
    open.store(!open.load());
    enqueue(WM_KILLFOCUS, 0);
    if (diagnostic)
      diagnostic("console_toggle", open.load() ? "open" : "closed");
    return 0;
  }
  if ((event == WM_KEYUP || event == WM_SYSKEYUP) && wparam == VK_F10)
    return 0;
  if (!open.load() && event == WM_LBUTTONDOWN &&
      gaps::captures_mouse(static_cast<short>(LOWORD(lparam)),
                           static_cast<short>(HIWORD(lparam)))) {
    gap_mouse_down = true;
    enqueue(WM_LBUTTONDOWN, static_cast<WPARAM>(lparam));
    return 0;
  }
  if (event == WM_LBUTTONUP && gap_mouse_down) {
    gap_mouse_down = false;
    return 0;
  }
  if (!open.load() && event == WM_MOUSEMOVE &&
      gaps::captures_mouse(static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))))
    enqueue(WM_MOUSEMOVE, static_cast<WPARAM>(lparam));
  if (!open.load() && gaps::captures_key(wparam) &&
      (event == WM_KEYDOWN || event == WM_SYSKEYDOWN)) {
    if ((wparam != VK_RETURN && wparam != 'A' && wparam != VK_F8) || !(lparam & (1LL << 30)))
      enqueue(WM_KEYDOWN, wparam);
    return 0;
  }
  if ((event == WM_KEYUP || event == WM_SYSKEYUP) && wparam == VK_F8)
    enqueue(WM_KEYUP, wparam);
  if (!open.load() && gaps::captures_key(wparam) && (event == WM_KEYUP || event == WM_SYSKEYUP))
    return 0;
  if (open.load() && event == WM_KEYDOWN && wparam == VK_INSERT) {
    if (GetKeyState(VK_SHIFT) & 0x8000) {
      enqueue(WM_CHAR, 22);
      return 0;
    }
    if (GetKeyState(VK_CONTROL) & 0x8000) {
      enqueue(WM_CHAR, 3);
      return 0;
    }
  }
  if (open.load() && (event == WM_KEYDOWN || event == WM_SYSKEYDOWN || event == WM_CHAR ||
                      event == WM_MOUSEWHEEL)) {
    enqueue(event == WM_SYSKEYDOWN ? WM_KEYDOWN : event, wparam);
    return 0;
  }
  if (open.load() && event == WM_INPUT)
    return DefWindowProcW(hwnd, event, wparam, lparam);
  if (open.load() && (event == WM_KEYUP || event == WM_SYSKEYUP || event == WM_SYSCHAR ||
                      event == WM_LBUTTONDOWN || event == WM_LBUTTONUP || event == WM_RBUTTONDOWN ||
                      event == WM_RBUTTONUP || event == WM_MOUSEMOVE))
    return 0;
  return CallWindowProcW(original_window, hwnd, event, wparam, lparam);
}

BOOL CALLBACK find_window(HWND hwnd, LPARAM) {
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd) && !GetWindow(hwnd, GW_OWNER)) {
    window = hwnd;
    return FALSE;
  }
  return TRUE;
}

DWORD WINAPI pad_hook(DWORD user, XINPUT_STATE *state) {
  const auto result = original_pad(user, state);
  if (result == ERROR_SUCCESS && state && (open.load() || release_pad.load())) {
    state->Gamepad = {};
    state->dwPacketNumber ^= 0x80000000;
  } else if (result == ERROR_SUCCESS && state && user == 0)
    state->Gamepad.wButtons = gaps::mask_pad(state->Gamepad.wButtons);
  return result;
}

bool setting_value(const std::string &value) {
  return !value.empty() && value.size() <= 256 &&
         std::none_of(value.begin(), value.end(),
                      [](unsigned char c) { return c < 32 || c == 127; });
}

bool start_connection() {
  connection_settings_current = thps12_ap_start(server.c_str(), slot.c_str(), password.c_str()) != 0;
  return connection_settings_current;
}

struct RestartCredentials {
  ULONGLONG expiration;
  std::array<char, 257> server, slot, password;
};
static_assert(sizeof(RestartCredentials) % CRYPTPROTECTMEMORY_BLOCK_SIZE == 0);

struct RestartPassword {
  volatile LONG available;
  RestartCredentials credentials;
};

std::wstring restart_mapping_name(std::wstring_view token) {
  const auto separator = token.find(L'-');
  if (separator == 0 || separator > 10 || separator + 1 >= token.size() || token.size() > 31 ||
      token.find_first_not_of(L"0123456789-", 0) != token.npos ||
      token.find(L'-', separator + 1) != token.npos)
    return {};
  return L"Local\\THPS12APRestart-" + std::wstring(token);
}

HANDLE create_restart_mapping(const std::wstring &name) {
  HANDLE raw_token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token))
    return nullptr;
  std::unique_ptr<void, decltype(&CloseHandle)> token(raw_token, CloseHandle);
  DWORD bytes = 0;
  GetTokenInformation(token.get(), TokenLogonSid, nullptr, 0, &bytes);
  if (!bytes)
    return nullptr;
  std::vector<unsigned char> buffer(bytes);
  if (!GetTokenInformation(token.get(), TokenLogonSid, buffer.data(), bytes, &bytes))
    return nullptr;
  const auto *groups = reinterpret_cast<const TOKEN_GROUPS *>(buffer.data());
  LPWSTR logon_sid = nullptr;
  if (groups->GroupCount != 1 || !ConvertSidToStringSidW(groups->Groups[0].Sid, &logon_sid))
    return nullptr;
  const std::unique_ptr<wchar_t, decltype(&LocalFree)> sid(logon_sid, LocalFree);
  const auto access = L"D:P(A;;GA;;;" + std::wstring(sid.get()) + L")";
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(access.c_str(), SDDL_REVISION_1,
                                                            &descriptor, nullptr))
    return nullptr;
  const std::unique_ptr<void, decltype(&LocalFree)> security(descriptor, LocalFree);
  SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), security.get(), FALSE};
  HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, 0,
                                     sizeof(RestartPassword), name.c_str());
  if (mapping && GetLastError() == ERROR_ALREADY_EXISTS) {
    CloseHandle(mapping);
    return nullptr;
  }
  return mapping;
}

void load_restart_password(std::wstring_view token) {
  const auto name = restart_mapping_name(token);
  if (name.empty())
    return;
  const std::unique_ptr<void, decltype(&CloseHandle)> mapping(
      OpenFileMappingW(FILE_MAP_WRITE, FALSE, name.c_str()), CloseHandle);
  if (!mapping)
    return;
  const std::unique_ptr<RestartPassword, decltype(&UnmapViewOfFile)> shared(
      static_cast<RestartPassword *>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0,
                                                   sizeof(RestartPassword))),
      UnmapViewOfFile);
  if (!shared || InterlockedExchange(&shared->available, 0) != 1)
    return;

  RestartCredentials credentials{};
  const std::unique_ptr<RestartCredentials, void (*)(RestartCredentials *)> wipe(
      &credentials, [](RestartCredentials *value) { SecureZeroMemory(value, sizeof(*value)); });
  std::memcpy(&credentials, &shared->credentials, sizeof(credentials));
  SecureZeroMemory(&shared->credentials, sizeof(shared->credentials));
  if (CryptUnprotectMemory(&credentials, sizeof(credentials), CRYPTPROTECTMEMORY_SAME_LOGON) &&
      GetTickCount64() < credentials.expiration && !credentials.server.back() &&
      !credentials.slot.back() && !credentials.password.back() &&
      server == credentials.server.data() && slot == credentials.slot.data())
    password.assign(credentials.password.data());
}

std::string argument(std::string value) {
  const auto first = value.find_first_not_of(" \t"), last = value.find_last_not_of(" \t");
  if (first == std::string::npos)
    return {};
  value = value.substr(first, last - first + 1);
  if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
    value = value.substr(1, value.size() - 2);
  return value;
}

std::string server_with_port(unsigned port) {
  const std::string_view address(server);
  const auto scheme = address.find("://");
  const auto first_delimiter = address.find_first_of("/?#");
  std::size_t start = 0;
  if (scheme != address.npos && scheme < first_delimiter) {
    const auto protocol = address.substr(0, scheme);
    if (protocol != "ws" && protocol != "wss")
      return {};
    start = scheme + 3;
  }
  const auto end = std::min(address.find_first_of("/?#", start), address.size());
  const auto authority = address.substr(start, end - start);
  const auto userinfo = authority.rfind('@');
  const auto host_start = userinfo == address.npos ? 0 : userinfo + 1;
  const auto host_and_port = authority.substr(host_start);
  if (host_and_port.empty() || host_and_port.find(' ') != address.npos)
    return {};

  auto separator = host_and_port.find(':');
  if (host_and_port.front() == '[') {
    const auto bracket = host_and_port.find(']');
    if (bracket == address.npos || bracket == 1)
      return {};
    separator = bracket + 1;
    if (separator < host_and_port.size() && host_and_port[separator] != ':')
      return {};
  }
  if (separator == 0 || (separator < host_and_port.size() &&
                         host_and_port.find(':', separator + 1) != address.npos))
    return {};
  const auto host_end = start + host_start + std::min(separator, host_and_port.size());
  return server.substr(0, host_end) + ":" + std::to_string(port) + server.substr(end);
}

void save_settings() {
  if (settings_file.empty())
    return;
  std::error_code error;
  if (!std::filesystem::exists(settings_file, error) && !error) {
    std::ofstream file(settings_file, std::ios::binary);
    file.put('\xff');
    file.put('\xfe');
    if (!file) {
      message("Could not create connection settings file");
      return;
    }
  }
  if (!WritePrivateProfileStringW(L"Connection", L"server", wide(server).c_str(),
                                  settings_file.c_str()) ||
      !WritePrivateProfileStringW(L"Connection", L"slot", wide(slot).c_str(),
                                  settings_file.c_str()) ||
      !WritePrivateProfileStringW(L"Markers", L"stats", show_stat_markers ? L"1" : L"0",
                                  settings_file.c_str()) ||
      !WritePrivateProfileStringW(L"Markers", L"symbols", show_symbol_markers ? L"1" : L"0",
                                  settings_file.c_str()))
    message("Could not save console settings. Values remain available for this "
            "session");
}

void complete_input() {
  selected = false;
  if (input != completion_value && input == L"/server ") {
    input += wide(server);
    return;
  }
  if (input != completion_value && input == L"/slot ") {
    input += wide(slot);
    return;
  }
  if (input != completion_value || completions.empty()) {
    completions.clear();
    completion_index = 0;
    for (const auto command :
         {L"/connect", L"/disconnect", L"/help", L"/items", L"/locations", L"/markers",
          L"/password", L"/port", L"/server", L"/slot", L"/status", L"/sync"})
      if (!input.empty() && std::wstring(command).rfind(input, 0) == 0)
        completions.emplace_back(command);
    if (input.rfind(L"/markers ", 0) == 0)
      for (const auto command : {L"/markers stats on", L"/markers stats off",
                                 L"/markers symbols on", L"/markers symbols off"})
        if (std::wstring(command).rfind(input, 0) == 0)
          completions.emplace_back(command);
    if (completions.empty())
      return;
  } else
    completion_index = (completion_index + 1) % completions.size();
  input = completions[completion_index] + L" ";
  completion_value = input;
}

void clipboard(bool paste) {
  if (!OpenClipboard(window)) {
    message("Clipboard is busy. Try again");
    return;
  }
  if (paste) {
    if (const auto handle = GetClipboardData(CF_UNICODETEXT)) {
      const auto bytes = GlobalSize(handle);
      if (const auto data = static_cast<const wchar_t *>(GlobalLock(handle))) {
        std::wstring value;
        const auto limit = std::min<std::size_t>(bytes / sizeof(wchar_t), 4096);
        for (std::size_t i = 0; i < limit && data[i] && value.size() < 256; ++i) {
          if (data[i] == L'\r' || data[i] == L'\n' || data[i] == L'\t')
            value += L' ';
          else if (data[i] >= 32 && data[i] != 127)
            value += data[i];
        }
        if (selected)
          input.clear();
        input += value.substr(0, 256 - input.size());
        selected = false;
        GlobalUnlock(handle);
      }
    }
  } else if (!input.empty()) {
    const auto bytes = (input.size() + 1) * sizeof(wchar_t);
    const auto handle = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (handle) {
      if (const auto data = GlobalLock(handle)) {
        std::memcpy(data, input.c_str(), bytes);
        GlobalUnlock(handle);
        if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, handle))
          GlobalFree(handle);
      } else
        GlobalFree(handle);
    }
  }
  CloseClipboard();
}

void character(WPARAM value) {
  if (value == 1)
    selected = !input.empty();
  else if (value == 3)
    clipboard(false);
  else if (value == 22)
    clipboard(true);
  else if (value >= 32 && value != 127) {
    if (selected)
      input.clear();
    selected = false;
    if (input.size() < 256)
      input.push_back(static_cast<wchar_t>(value));
  }
}

void submit() {
  const auto command = utf8(input);
  if (command.empty()) {
    input.clear();
    return;
  }
  std::istringstream parser(command);
  std::string token, args;
  parser >> token;
  std::getline(parser >> std::ws, args);
  if (token == "/password") {
    connection_settings_current = false;
    password = args;
    message(password.empty() ? "Session password cleared"
                             : "Connection password set for this session");
  } else {
    message("> " + command);
    if (history.empty() || history.back() != input) {
      if (history.size() == 64)
        history.pop_front();
      history.push_back(input);
    }
    if (token == "/help") {
      message("Tab completes (repeat to cycle). Ctrl+A selects input, Ctrl+C "
              "copies input, Ctrl+V / Shift+Insert pastes. Up/Down browses "
              "history. PageUp/PageDown scrolls.");
      message("/server [address], /slot [name] show/set saved connection "
              "settings. Run /connect to use those settings, or pass /connect "
              "<server> <slot>. /password [value] stays in memory.");
      message("/port <number> changes the port in the saved server address.");
      message("/markers stats on|off: orange stat crosses. /markers symbols "
              "on|off: green VV crosses. Settings are saved per AP profile. "
              "Markers are visible through walls and disappear when collected.");
      thps12_ap_command("/help");
    } else if (token == "/markers") {
      std::istringstream values(args);
      std::string kind, value, extra;
      values >> kind >> value >> extra;
      if ((!kind.empty() && kind != "stats" && kind != "symbols") ||
          (!value.empty() && value != "on" && value != "off") || !extra.empty())
        message("Usage: /markers [stats|symbols [on|off]]");
      else {
        if (!value.empty())
          set_marker_enabled(kind == "symbols", value == "on");
        message(std::string("Pickup markers: stats ") +
                (show_stat_markers ? "on (orange)" : "off") + ", symbols " +
                (show_symbol_markers ? "on (green)" : "off"));
      }
    } else if (token == "/server" || token == "/slot") {
      const auto value = argument(args);
      auto &setting = token == "/server" ? server : slot;
      if (!value.empty()) {
        if (setting_value(value)) {
          connection_settings_current = false;
          setting = value;
          save_settings();
        } else
          message("Setting must contain 1-256 UTF-8 bytes without control "
                  "characters");
      }
      message(token + " " + setting);
    } else if (token == "/port") {
      const auto value = argument(args);
      unsigned port = 0;
      const auto *end = value.data() + value.size();
      const auto parsed = std::from_chars(value.data(), end, port);
      if (parsed.ec != std::errc{} || parsed.ptr != end || port == 0 || port > 65535)
        message("Usage: /port <number from 1 to 65535>");
      else if (auto address = server_with_port(port); setting_value(address)) {
        connection_settings_current = false;
        server = std::move(address);
        save_settings();
        message("/server " + server);
      } else
        message("Set a valid address with /server before changing its port");
    } else if (token == "/connect") {
      if (settings_file.empty())
        message("Launch THPS1+2 in Archipelago mode from Steam to connect.");
      else if (!args.empty()) {
        std::istringstream values(args);
        std::string address, name;
        values >> address;
        std::getline(values >> std::ws, name);
        name = argument(name);
        if (!setting_value(address) || !setting_value(name))
          message("Usage: /connect [server slot] (or set /server and /slot first)");
        else {
          server = address;
          slot = name;
          save_settings();
          start_connection();
        }
      } else {
        save_settings();
        start_connection();
      }
    } else
      thps12_ap_command(command.c_str());
  }
  input.clear();
  selected = false;
  completions.clear();
  history_index = -1;
  scroll = 0;
}

void key(WPARAM value) {
  if (value == VK_ESCAPE)
    open.store(false);
  else if (value == VK_TAB)
    complete_input();
  else if (value == VK_RETURN)
    submit();
  else if (value == VK_BACK && !input.empty()) {
    if (selected)
      input.clear();
    else
      input.pop_back();
    selected = false;
  } else if (value == VK_PRIOR)
    scroll += 5;
  else if (value == VK_NEXT)
    scroll = std::max(0, scroll - 5);
  else if ((value == VK_UP || value == VK_DOWN) && !history.empty()) {
    if (history_index < 0)
      history_index = static_cast<int>(history.size());
    history_index =
        std::clamp(history_index + (value == VK_UP ? -1 : 1), 0, static_cast<int>(history.size()));
    input = history_index == static_cast<int>(history.size())
                ? L""
                : history[static_cast<std::size_t>(history_index)];
    selected = false;
  }
}

} // namespace

bool enabled() {
  return !settings_file.empty();
}

bool is_open() {
  return open.load();
}

std::wstring input_prompt(std::size_t columns) {
  auto display = input;
  const auto first = display.find_first_not_of(L" \t");
  if (first != std::wstring::npos && display.compare(first, 9, L"/password") == 0 &&
      display.size() > first + 9 && (display[first + 9] == L' ' || display[first + 9] == L'\t'))
    display = L"/password " + std::wstring(display.size() - first - 10, L'*');
  if (display.size() > columns)
    display.erase(0, display.size() - columns);
  return (selected ? L"> [selected] " : L"> ") + display + L"_";
}

bool attach_window() {
  if (!window) {
    EnumWindows(find_window, 0);
    if (window) {
      SetLastError(0);
      const auto previous =
          SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&window_hook));
      if (!previous && GetLastError()) {
        window = nullptr;
        return false;
      }
      original_window = reinterpret_cast<WNDPROC>(previous);
      if (diagnostic)
        diagnostic("console_input", "Attached to window " +
                                        std::to_string(reinterpret_cast<std::uintptr_t>(window)));
    }
  }
  return true;
}

void poll_input(bool classic) {
  bool gap_pad_down = false;
  if (original_pad) {
    XINPUT_STATE state{};
    if (original_pad(0, &state) == ERROR_SUCCESS) {
      const WORD buttons = state.Gamepad.wButtons;
      const WORD pressed = static_cast<WORD>(buttons & ~previous_buttons);
      const bool has_focus = focused.load();
      if (!buttons)
        release_pad.store(false);
      if (has_focus &&
          (buttons & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START)) ==
              (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START) &&
          (pressed & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START))) {
        release_pad.store(true);
        open.store(!open.load());
      } else if (has_focus && open.load()) {
        release_pad.store(true);
        if (pressed & XINPUT_GAMEPAD_X)
          keypad = !keypad;
        if (pressed & XINPUT_GAMEPAD_B) {
          if (keypad)
            keypad = false;
          else
            key(VK_ESCAPE);
        }
        if (keypad) {
          if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
            --keypad_index;
          if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
            ++keypad_index;
          if (pressed & XINPUT_GAMEPAD_DPAD_UP)
            keypad_index -= 16;
          if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
            keypad_index += 16;
          keypad_index = std::clamp(keypad_index, 0, static_cast<int>(keypad_chars.size()) - 1);
          if (pressed & XINPUT_GAMEPAD_A)
            character(keypad_chars[static_cast<std::size_t>(keypad_index)]);
          if (pressed & XINPUT_GAMEPAD_Y)
            key(VK_BACK);
          if (pressed & XINPUT_GAMEPAD_START)
            submit();
        } else {
          if (pressed & XINPUT_GAMEPAD_A)
            key(VK_RETURN);
          if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
            key(VK_TAB);
          if (pressed & XINPUT_GAMEPAD_DPAD_UP)
            key(VK_PRIOR);
          if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
            key(VK_NEXT);
          if (pressed & XINPUT_GAMEPAD_Y) {
            input = L"/status";
            submit();
          }
        }
      } else if (has_focus && !release_pad.load()) {
        gaps::pad(pressed);
        gap_pad_down = (buttons & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) ==
                       (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER);
      }
      previous_buttons = buttons;
    } else {
      if ((previous_buttons & 0x0300) == 0x0300)
        gaps::cancel_shortcut();
      previous_buttons = 0;
    }
  }
  std::deque<Action> batch;
  {
    std::lock_guard<std::mutex> lock(input_mutex);
    batch.swap(actions);
  }
  for (const auto action : batch) {
    if (action.message == WM_KILLFOCUS) {
      gap_keyboard_down = false;
      gaps::cancel_shortcut();
    } else if ((action.message == WM_KEYDOWN || action.message == WM_KEYUP) &&
               action.value == VK_F8) {
      gap_keyboard_down = action.message == WM_KEYDOWN && !open.load() && focused.load() && classic;
      if (!open.load() && focused.load() && classic)
        gaps::shortcut(gap_keyboard_down || gap_pad_down, GetTickCount64());
    } else if (action.message == WM_KEYDOWN) {
      if (!open.load() && gaps::captures_key(action.value))
        gaps::key(action.value);
      else
        key(action.value);
    } else if (action.message == WM_CHAR)
      character(action.value);
    else if (action.message == WM_MOUSEWHEEL)
      scroll = std::max(0, scroll + (GET_WHEEL_DELTA_WPARAM(action.value) > 0 ? 3 : -3));
    else if (action.message == WM_LBUTTONDOWN && !open.load())
      gaps::mouse(static_cast<short>(LOWORD(action.value)),
                  static_cast<short>(HIWORD(action.value)));
    else if (action.message == WM_MOUSEMOVE && !open.load())
      gaps::hover(static_cast<short>(LOWORD(action.value)),
                  static_cast<short>(HIWORD(action.value)));
  }
  if (open.load() || !focused.load() || release_pad.load() || !classic) {
    gap_keyboard_down = false;
    gaps::cancel_shortcut();
  } else
    gaps::shortcut(gap_keyboard_down || gap_pad_down, GetTickCount64());
}
} // namespace detail

using namespace detail;

static void select_settings_file(const std::filesystem::path &file) {
  if (!file.is_absolute())
    throw std::runtime_error("Console settings require an absolute path");
  settings_file = file;
  show_stat_markers = GetPrivateProfileIntW(L"Markers", L"stats", 0, file.c_str()) == 1;
  show_symbol_markers = GetPrivateProfileIntW(L"Markers", L"symbols", 0, file.c_str()) == 1;
}

void save_connection(const std::filesystem::path &file) {
  select_settings_file(file);
  save_settings();
}

void *share_restart_password(std::wstring_view token) {
  if (!connection_settings_current || password.empty() || password.size() > 256 ||
      !setting_value(server) || !setting_value(slot))
    return nullptr;
  const auto name = restart_mapping_name(token);
  if (name.empty())
    return nullptr;
  std::unique_ptr<void, decltype(&CloseHandle)> mapping(create_restart_mapping(name), CloseHandle);
  if (!mapping)
    return nullptr;
  const std::unique_ptr<RestartPassword, decltype(&UnmapViewOfFile)> shared(
      static_cast<RestartPassword *>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0,
                                                   sizeof(RestartPassword))),
      UnmapViewOfFile);
  if (!shared)
    return nullptr;

  RestartCredentials credentials{};
  credentials.expiration = GetTickCount64() + 120000;
  std::copy(server.begin(), server.end(), credentials.server.begin());
  std::copy(slot.begin(), slot.end(), credentials.slot.begin());
  std::copy(password.begin(), password.end(), credentials.password.begin());
  const bool encrypted =
      CryptProtectMemory(&credentials, sizeof(credentials), CRYPTPROTECTMEMORY_SAME_LOGON) != 0;
  if (encrypted)
    std::memcpy(&shared->credentials, &credentials, sizeof(credentials));
  SecureZeroMemory(&credentials, sizeof(credentials));
  if (!encrypted)
    return nullptr;
  InterlockedExchange(&shared->available, 1);
  return mapping.release();
}

bool configure(const std::filesystem::path &file, std::wstring_view restart_token) {
  select_settings_file(file);
  bool saved = true;
  for (const auto &[key, setting] :
       {std::pair<const wchar_t *, std::string *>{L"server", &server}, {L"slot", &slot}}) {
    wchar_t value[1024]{};
    const auto length =
        GetPrivateProfileStringW(L"Connection", key, L"", value, 1024, file.c_str());
    const auto decoded = utf8(std::wstring(value, length));
    if (setting_value(decoded)) {
      if (*setting != decoded)
        connection_settings_current = false;
      *setting = decoded;
    } else {
      saved = false;
      if (length)
        message("Invalid saved connection setting. The session value was retained");
    }
  }
  if (!saved || thps12_ap_ready())
    return false;
  if (!restart_token.empty())
    load_restart_password(restart_token);
  if (!start_connection()) {
    message("Automatic connection failed. Use /server, /slot and /connect to retry.");
    return false;
  }
  message("Connecting using saved server and slot...");
  return true;
}

void open_connection_prompt() {
  open.store(true);
  message("Set /server and /slot, then /connect. Use /password if the room requires one.");
}

bool marker_enabled(bool symbol) {
  return symbol ? show_symbol_markers : show_stat_markers;
}

void set_marker_enabled(bool symbol, bool enabled) {
  auto &setting = symbol ? show_symbol_markers : show_stat_markers;
  if (setting != enabled) {
    setting = enabled;
    save_settings();
  }
}

bool install_gamepad_hook() {
  return MH_CreateHookApi(L"xinput1_4.dll", "XInputGetState", reinterpret_cast<void *>(&pad_hook),
                          reinterpret_cast<void **>(&original_pad)) == MH_OK;
}

} // namespace thps12::console
