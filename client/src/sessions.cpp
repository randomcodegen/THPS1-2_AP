#include "thps12/sessions.hpp"
#include "thps12/api.h"
#include "thps12/state.hpp"
#include <algorithm>
#include <array>
#include <windows.h>
#include <bcrypt.h>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace thps12::sessions {
namespace {
std::filesystem::path save_parent;
std::string loaded_suffix, prepared_identity, message;
Store loaded_store = Store::Steam;

std::string_view prefix(Store store) {
  return store == Store::Epic ? "ArchipelagoEpic" : "Archipelago";
}

std::string bootstrap_suffix(Store store) {
  return std::string(prefix(store)) + "Test";
}
} // namespace

bool valid_suffix(const std::string &suffix, Store store) {
  const auto label = prefix(store);
  return suffix == bootstrap_suffix(store) ||
         (suffix.size() == label.size() + 65 && suffix.compare(0, label.size(), label) == 0 &&
          suffix[label.size()] == '_' &&
          std::all_of(suffix.begin() + label.size() + 1, suffix.end(),
                      [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }));
}

std::string suffix_for(const std::string &identity, Store store) {
  if (identity.empty() || identity.size() > 1024)
    throw std::runtime_error("Invalid AP session identity");
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
    throw std::runtime_error("Cannot initialize session hash");
  std::array<unsigned char, 32> hash{};
  const auto status = BCryptHash(
      algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char *>(identity.data())),
      static_cast<ULONG>(identity.size()), hash.data(), static_cast<ULONG>(hash.size()));
  BCryptCloseAlgorithmProvider(algorithm, 0);
  if (status < 0)
    throw std::runtime_error("Cannot hash AP session");
  std::ostringstream result;
  result << prefix(store) << '_';
  for (auto byte : hash)
    result << std::hex << std::setfill('0') << std::setw(2) << static_cast<unsigned>(byte);
  return result.str();
}

std::string preferred_suffix(const std::filesystem::path &parent, Store store) {
  const auto suffix_for_setup = bootstrap_suffix(store);
  const auto bootstrap = parent / ("Saved_" + suffix_for_setup) / "Archipelago";
  std::ifstream selector(bootstrap / "native-session.json", std::ios::binary);
  try {
    char buffer[4096];
    selector.read(buffer, sizeof buffer);
    if (selector.eof() && selector.gcount()) {
      const auto selected = thps12::parse_json(std::string(buffer, static_cast<size_t>(selector.gcount())));
      const auto suffix = selected["suffix"].asString();
      if (selected["schema"].asInt() == 1 &&
          suffix == suffix_for(selected["identity"].asString(), store))
        return suffix;
    }
  } catch (const std::exception &) {
    // a stale selector can be recovered from the bootstrap profile
  }
  return suffix_for_setup;
}

void initialize(const std::filesystem::path &parent, const std::string &suffix, Store store) {
  if (!parent.is_absolute() || !valid_suffix(suffix, store))
    throw std::runtime_error("Invalid AP save root/suffix");
  save_parent = parent;
  loaded_suffix = suffix;
  loaded_store = store;
  prepared_identity.clear();
  message.clear();
}

bool tick() {
  if (!thps12_ap_ready())
    return false;
  const std::string identity = thps12_ap_identity();
  const auto suffix = suffix_for(identity, loaded_store);
  if (identity != prepared_identity) {
    const auto current = save_parent / ("Saved_" + loaded_suffix) / "Archipelago";
    const auto target = save_parent / ("Saved_" + suffix) / "Archipelago";
    const auto shared = save_parent / ("Saved_" + bootstrap_suffix(loaded_store)) / "Archipelago";
    std::filesystem::create_directories(target);
    std::filesystem::create_directories(shared);
    if (current != target && std::filesystem::exists(current / "console.ini"))
      std::filesystem::copy_file(current / "console.ini", target / "console.ini",
                                 std::filesystem::copy_options::overwrite_existing);
    Json::Value data;
    data["schema"] = 1;
    data["suffix"] = suffix;
    data["identity"] = identity;
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    const auto temporary = shared / "native-session.json.tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file << Json::writeString(writer, data);
    file.flush();
    if (!file)
      throw std::runtime_error("Cannot prepare native AP profile");
    file.close();
    if (!MoveFileExW(temporary.c_str(), (shared / "native-session.json").c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
      throw std::runtime_error("Cannot commit native AP profile selection");
    prepared_identity = identity;
  }
  if (suffix == loaded_suffix) {
    message.clear();
    return true;
  }
  message = loaded_store == Store::Epic
                ? "AP seed profile prepared. Close the game and relaunch it from Epic Games Launcher."
                : "AP seed profile prepared. Close the game and press Play in Steam to load it.";
  thps12_ap_stop();
  return false;
}

const std::string &notice() {
  return message;
}
} // namespace thps12::sessions
