#include "network_compat.h"

#include <ctype.h>
#include <string.h>

static bool ascii_iequals(char const *a, char const *b)
{
	if (!a || !b) return false;
	while (*a && *b)
	{
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return false;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

long oh2_network_get_local_executable_type(oh2_network_compat_mode mode)
{
	/* _network_executable_type_profile = 3, _network_executable_type_release = 4 */
	return (mode == OH2_NET_COMPAT_PROFILE) ? 3L : 4L;
}

oh2_network_compat_mode oh2_network_compat_mode_from_string(char const *str)
{
	if (str && ascii_iequals(str, "profile"))
		return OH2_NET_COMPAT_PROFILE;
	return OH2_NET_COMPAT_RETAIL;
}

char const *oh2_network_compat_mode_to_string(oh2_network_compat_mode mode)
{
	return (mode == OH2_NET_COMPAT_PROFILE) ? "profile" : "retail";
}

bool oh2_network_build_string_is_exact(char const *build_string)
{
	if (!build_string) return false;
	return strcmp(build_string, "02.09.27.09809") == 0;
}

bool oh2_network_build_is_compatible(
	long local_type,
	long local_version,
	long local_compatible_version,
	long remote_type,
	long remote_version,
	long remote_compatible_version)
{
	if (remote_type != local_type) return false;
	if (remote_version < local_compatible_version) return false;
	if (local_version < remote_compatible_version) return false;
	return true;
}

char const *oh2_network_format_compat_hint(long local_type, long remote_type)
{
	if (local_type == 4 && remote_type == 3)
		return "Remote peer is legacy Profile build (type 3); restart with --profile-net to connect.";
	if (local_type == 3 && remote_type == 4)
		return "Remote peer is Retail Shipping build (type 4); restart with --retail-net to connect.";
	return "";
}
