#pragma once
#include <stdint.h>
#if defined(_WIN32) && defined(THPS12_AP_BUILD)
#define THPS12_EXPORT __declspec(dllexport)
#elif defined(_WIN32)
#define THPS12_EXPORT __declspec(dllimport)
#else
#define THPS12_EXPORT
#endif
#ifdef __cplusplus
extern "C" {
#endif
// Returns 1 on success. Errors are included in the next snapshots messages
THPS12_EXPORT int thps12_ap_start(const char *server, const char *slot, const char *password);
// UTF-8 directory for pending checks
// NULL disables/releases storage
THPS12_EXPORT int thps12_ap_storage(const char *directory);
THPS12_EXPORT void thps12_ap_stop(void);
THPS12_EXPORT int thps12_ap_tick(void);
THPS12_EXPORT int thps12_ap_command(const char *command);
THPS12_EXPORT int thps12_ap_complete(int64_t location);
// Record an earned competition medal, including locked lower tiers
THPS12_EXPORT int thps12_ap_record_medal(int64_t location);
// Read-only: 1 = owned, 0 = locked/unknown/unsynchronized
THPS12_EXPORT int thps12_ap_owns(int64_t item);
// Counts received copies of a known item
THPS12_EXPORT int thps12_ap_count(int64_t item);
// Spendable AP shop cash, or -1 when the slot
// uses native cash or is unsynchronized
THPS12_EXPORT int64_t thps12_ap_shop_cash(void);
// Consume queued 100-point combo bonuses
THPS12_EXPORT int thps12_ap_take_score_bonus(int maximum);
THPS12_EXPORT int thps12_ap_available(int64_t location);
THPS12_EXPORT int thps12_ap_shop_stage_locked(int64_t location);
THPS12_EXPORT int thps12_ap_has_location(int64_t location);

enum { THPS12_STAT_POINT_CHECKS = 1, THPS12_VV_SYMBOL_CHECKS = 2 };

THPS12_EXPORT unsigned thps12_ap_pickup_checks(void);
THPS12_EXPORT int thps12_ap_tracks_progress(int64_t location);
// Return checked or locally pending state
THPS12_EXPORT int thps12_ap_completed(int64_t location);
THPS12_EXPORT int thps12_ap_needs_goal_check(int64_t location);
THPS12_EXPORT int thps12_ap_ready(void);
THPS12_EXPORT int thps12_ap_connecting(void);
// Synchronized server/seed/team/slot identity
THPS12_EXPORT const char *thps12_ap_identity(void);
// Selected skater's gameplay tag. Empty before sync
THPS12_EXPORT const char *thps12_ap_skater(void);
// Rolled custom-skater baseline by vanilla stat index
// 0 when the seed uses defaults
THPS12_EXPORT uint8_t thps12_ap_starting_stat(uint8_t stat);
THPS12_EXPORT uint32_t thps12_ap_starter_piece(const char *slot);
THPS12_EXPORT int64_t thps12_ap_starter_reward(uint8_t index);
// ETrickCategory byte, with FTrickData.bSpecial as 0 or 1
// Ollie/Transfer remain available always
THPS12_EXPORT int thps12_ap_allows_trick(uint8_t category, int special);
THPS12_EXPORT int thps12_ap_allows_wallride(void);
// UTF-8 JSON, valid until the next snapshot call
THPS12_EXPORT const char *thps12_ap_snapshot(void);
// Returns the current view only when it differs from the caller's revision
THPS12_EXPORT const char *thps12_ap_update_view(uint64_t *revision);
// Drains messages as JSON. Returns NULL when there are no messages
THPS12_EXPORT const char *thps12_ap_messages(void);
// Scouted shop reward {name, player_name, player, item, color}
THPS12_EXPORT const char *thps12_ap_shop_item(int64_t location);
THPS12_EXPORT uint64_t thps12_ap_shop_revision(void);
#ifdef __cplusplus
}
#endif
