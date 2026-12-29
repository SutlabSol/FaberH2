/* Clean-room native Halo 2 TU1.5 session host/join bridge.
 * Kept separate from master_browser.cpp to avoid <winsock2.h> macro collisions
 * with TU1.5 networking headers and guarantee exact struct layouts.
 */

#include "cseries/cseries.h"
#include "main/level_definitions.h"
#include "main/levels.h"
#include "memory/data.h"
#include "networking/logic/network_life_cycle.h"
#include "networking/logic/network_session_interface.h"
#include "networking/messages/network_messages.h"
#include "networking/network_game_definitions.h"
#include "networking/network_globals.h"
#include "networking/network_utilities.h"
#include "networking/session/network_session.h"
#include "networking/transport/transport.h"
#include "networking/transport/transport_security.h"
#include "scenario/scenario.h"
#include "port/port_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool map_stem_matches(char const *scenario_path, char const *want_name)
{
	if (!scenario_path || !want_name || !want_name[0]) return false;
	char const *tail = strrchr(scenario_path, '\\');
	char const *ftail = strrchr(scenario_path, '/');
	if (ftail > tail) tail = ftail;
	tail = tail ? tail + 1 : scenario_path;
	if (_stricmp(tail, want_name) == 0) return true;
	char stripped[128];
	_snprintf_s(stripped, sizeof(stripped), _TRUNCATE, "%s", tail);
	char *dot = strrchr(stripped, '.');
	if (dot && _stricmp(dot, ".map") == 0) *dot = '\0';
	return _stricmp(stripped, want_name) == 0;
}

static bool ensure_local_player_id(s_player_identifier *out_pid)
{
	if (!out_pid) return false;
	csmemset(out_pid, 0, sizeof(*out_pid));
	if (network_session_interface_get_local_user_identifier(0, out_pid))
	{
		return true;
	}
	/* Synthesize a stable non-zero local player identifier from local machine ID */
	unsigned __int64 mid = transport_get_local_machine_id();
	if (mid == 0) mid = 0x0248320000000001ULL;
	csmemcpy(out_pid->identifier, &mid, sizeof(mid));
	long idx = network_session_interface_add_local_user(out_pid);
	return (idx != NONE) || true;
}

bool oh2_native_session_host_start(char const *map_name, char const *variant_name, char const *server_name)
{
	(void)variant_name;
	c_network_observer *obs = NULL;
	if (!network_life_cycle_get_observer(&obs) || !obs)
	{
		return false;
	}
	c_network_session *session = NULL;
	if (!network_life_cycle_in_squad_session(&session) || !session || session->session_class() != _network_session_class_system_link)
	{
		if (!network_life_cycle_create_system_link_squad())
		{
			port_log("tu15-bridge: network_life_cycle_create_system_link_squad() failed");
			return false;
		}
	}

	s_player_identifier pid;
	ensure_local_player_id(&pid);

	if (server_name && server_name[0])
	{
		wchar_t wname[64] = {};
		mbstowcs(wname, server_name, 63);
		network_session_interface_set_local_name(wname, wname);
	}
	network_squad_session_set_privacy_mode(_network_game_privacy_open);

	if (map_name && map_name[0] && global_scenario_try_and_get() != NULL)
	{
		s_data_array *mp_maps = levels_get_multiplayer_map_handles();
		if (mp_maps)
		{
			c_data_iterator<s_level_handle_datum> it;
			it.begin(mp_maps);
			while (it.next())
			{
				s_level_handle_datum *d = it.get_datum();
				s_multiplayer_ui_level_definition const *lvl = levels_get_multiplayer_ui_level(d->map_id);
				if (lvl && map_stem_matches(lvl->scenario_file, map_name))
				{
					network_squad_session_set_map(_campaign_id_none, d->map_id, lvl->scenario_file);
					break;
				}
			}
		}
	}

	s_transport_secure_identifier sid = {};
	s_transport_secure_key skey = {};
	if (network_life_cycle_get_secure_identifier(&sid, &skey))
	{
		port_log("tu15-bridge: native TU1.5 system-link host active (game_port=%u)",
			(unsigned)oh2_xnet_get_bound_game_port());
		return true;
	}
	port_log("tu15-bridge: created squad session (awaiting secure key)");
	return true;
}

bool oh2_native_session_get_info(uint8_t out_sid[8], uint8_t out_skey[16], uint16_t *out_game_port)
{
	c_network_observer *obs = NULL;
	if (!network_life_cycle_get_observer(&obs) || !obs)
	{
		return false;
	}
	c_network_session *session = NULL;
	if (!network_life_cycle_in_squad_session(&session) || !session)
	{
		return false;
	}
	if (session->session_class() == _network_session_class_offline)
	{
		return false;
	}
	s_transport_secure_identifier sid = {};
	s_transport_secure_key skey = {};
	if (!network_life_cycle_get_secure_identifier(&sid, &skey))
	{
		return false;
	}
	if (out_sid) csmemcpy(out_sid, sid.data, 8);
	if (out_skey) csmemcpy(out_skey, skey.data, 16);
	if (out_game_port) *out_game_port = oh2_xnet_get_bound_game_port();
	return true;
}

bool oh2_native_session_join(
	char const *host_ipv4,
	uint16_t game_port,
	uint8_t const sid[8],
	uint8_t const skey[16],
	char const *server_name)
{
	if (!host_ipv4 || !host_ipv4[0] || !sid || !skey)
	{
		return false;
	}
	c_network_observer *obs = NULL;
	if (!network_life_cycle_get_observer(&obs) || !obs)
	{
		return false;
	}
	/* Parse IPv4 dotted-quad into network byte order without pulling <winsock2.h> */
	unsigned int a = 0, b = 0, c = 0, d = 0;
	if (sscanf_s(host_ipv4, "%u.%u.%u.%u", &a, &b, &c, &d) != 4 ||
		a > 255 || b > 255 || c > 255 || d > 255)
	{
		port_log("tu15-bridge: invalid host IPv4 '%s'", host_ipv4);
		return false;
	}
	uint32_t ipv4_net =
		((uint32_t)a) |
		((uint32_t)b << 8) |
		((uint32_t)c << 16) |
		((uint32_t)d << 24);

	s_network_squad_status_data status;
	csmemset(&status, 0, sizeof(status));
	status.protocol = k_network_protocol_version;
	status.platform = _transport_platform_xbox;
	network_get_build_identifiers(
		&status.executable_type,
		&status.executable_version,
		&status.compatible_version);
	status.session_class = (short)_network_session_class_system_link;
	status.session_type = (short)_network_session_type_squad;
	status.session_privacy_mode = (short)_network_game_privacy_open;
	if (server_name && server_name[0])
	{
		mbstowcs(status.session_name, server_name, NUMBEROF(status.session_name) - 1);
	}
	csmemcpy(status.session_id.data, sid, 8);
	csmemcpy(status.session_key.data, skey, 16);
	oh2_xnet_build_peer_xnaddr(ipv4_net, game_port ? game_port : 1000, (uint8_t *)&status.host_address);
	status.open_public_slot_count = 15;
	status.current_public_players = 1;

	s_player_identifier pid;
	ensure_local_player_id(&pid);

	port_log("tu15-bridge: calling network_life_cycle_join_game(%s:%u)", host_ipv4, (unsigned)(game_port ? game_port : 1000));
	network_life_cycle_join_game(&status, 1, &pid);
	return true;
}
