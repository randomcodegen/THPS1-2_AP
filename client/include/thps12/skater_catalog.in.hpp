#pragma once
#include <array>
inline constexpr std::array skater_stat_names{
    "Air",    "Hangtime",   "Ollie",        "Speed",       "Spin",
    "Switch", "Flip Speed", "Rail Balance", "Lip Balance", "Manual Balance"};
inline constexpr const char *skater_catalog_json =
    R"skaters(@SKATER_CATALOG_JSON@)skaters";
inline constexpr const char *skater_stats_json =
    R"stats(@SKATER_STATS_JSON@)stats";
