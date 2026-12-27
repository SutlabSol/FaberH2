#ifndef __OPENH2_SAVE_GUARD_H__
#define __OPENH2_SAVE_GUARD_H__
#pragma once

/* Clean-room crash-safe atomic backup & recovery guard for persistent save files.
 * Halo 2 overwrites saved games and profiles in place across multiple writes with
 * the signature written last; a crash or power cut mid-write destroys both versions.
 *
 * Lifecycle:
 *   - On open/read:  oh2_save_guard_recover(host_path) restores <host_path>.oh2bak if left behind.
 *   - Before write:  oh2_save_guard_begin_write(host_path) copies existing file to .oh2bak.tmp -> .oh2bak.
 *   - After flush:   oh2_save_guard_commit(host_path) removes .oh2bak.
 *   - On failure:    oh2_save_guard_rollback(host_path) restores .oh2bak over host_path.
 */

bool oh2_save_guard_recover(char const *host_path);
bool oh2_save_guard_begin_write(char const *host_path);
bool oh2_save_guard_commit(char const *host_path);
bool oh2_save_guard_rollback(char const *host_path);
bool oh2_save_guard_has_backup(char const *host_path);

#endif // __OPENH2_SAVE_GUARD_H__
