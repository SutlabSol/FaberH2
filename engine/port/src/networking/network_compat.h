#ifndef __OPENH2_NETWORK_COMPAT_H__
#define __OPENH2_NETWORK_COMPAT_H__
#pragma once

/* Network executable-type compatibility helpers (m0-retail.md audit):
 * - Retail Xbox default.xbe advertises/requires executable_type = 4 (release).
 * - sep27 Profile builds advertise/require executable_type = 3 (profile).
 * Version checking (exact 02.09.27.09809 / 9809) is NEVER disabled.
 */

enum oh2_network_compat_mode
{
	OH2_NET_COMPAT_RETAIL = 0,  /* Default: _network_executable_type_release (4) */
	OH2_NET_COMPAT_PROFILE = 1  /* Fallback: _network_executable_type_profile (3) */
};

long oh2_network_get_local_executable_type(oh2_network_compat_mode mode);
oh2_network_compat_mode oh2_network_compat_mode_from_string(char const *str);
char const *oh2_network_compat_mode_to_string(oh2_network_compat_mode mode);

/* Exact stock sep27/Shipping build admission rules (build_string == "02.09.27.09809"). */
bool oh2_network_build_string_is_exact(char const *build_string);
bool oh2_network_build_is_compatible(
	long local_type,
	long local_version,
	long local_compatible_version,
	long remote_type,
	long remote_version,
	long remote_compatible_version);

char const *oh2_network_format_compat_hint(long local_type, long remote_type);

#endif // __OPENH2_NETWORK_COMPAT_H__
