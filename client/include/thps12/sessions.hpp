#pragma once
#include <filesystem>
#include <string>

namespace thps12::sessions {
enum class Store { Steam, Epic };
bool valid_suffix(const std::string &suffix, Store store = Store::Steam);
std::string suffix_for(const std::string &identity, Store store = Store::Steam);
std::string preferred_suffix(const std::filesystem::path &save_parent, Store store = Store::Steam);
void initialize(const std::filesystem::path &save_parent, const std::string &suffix,
                Store store = Store::Steam);
// prepares the correct profile, then disconnects if a restart is required
bool tick();
const std::string &notice();
} // namespace thps12::sessions
