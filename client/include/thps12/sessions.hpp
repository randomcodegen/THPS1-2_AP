#pragma once
#include <filesystem>
#include <string>

namespace thps12::sessions {
bool valid_suffix(const std::string &suffix);
std::string suffix_for(const std::string &identity);
std::string preferred_suffix(const std::filesystem::path &save_parent);
void initialize(const std::filesystem::path &save_parent, const std::string &suffix);
// prepares the correct profile, then disconnects if a restart is required
bool tick();
const std::string &notice();
} // namespace thps12::sessions
