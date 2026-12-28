#include "halostats_telemetry.h"

#if !defined(OPENH2_UNIT_TEST)
#include "http_client.h"
#include "../platform/faberlive_profile.h"
#include "port/port_runtime.h"
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <ctype.h>
#include <condition_variable>
#include <mutex>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <thread>
#include <algorithm>

namespace {

struct s_campaign_mission_map
{
	char const *scenario;
	char const *key;
};

static s_campaign_mission_map const k_campaign_missions[] =
{
	{ "01a_tutorial",       "h2_armory" },
	{ "01b_spacestation",   "h2_cairo" },
	{ "03a_oldmombasa",     "h2_outskirts" },
	{ "03b_newmombasa",     "h2_metropolis" },
	{ "04a_gasgiant",       "h2_arbiter" },
	{ "04b_floodlab",       "h2_oracle" },
	{ "05a_deltaapproach",  "h2_delta_halo" },
	{ "05b_deltatowers",    "h2_regret" },
	{ "06a_sentinelwalls",  "h2_sacred_icon" },
	{ "06b_floodzone",      "h2_quarantine" },
	{ "07a_highcharity",    "h2_gravemind" },
	{ "07b_forerunnership", "h2_uprising" },
	{ "08a_deltacliffs",    "h2_high_charity" },
	{ "08b_deltacontrol",   "h2_great_journey" }
};
static const int k_campaign_mission_count = (int)(sizeof(k_campaign_missions) / sizeof(k_campaign_missions[0]));
static const uint32_t k_monopolized_max_seconds = 10800u; /* 3 hours */

struct s_telemetry_state
{
	std::mutex mtx;
	bool initialized = false;
	char save_path[512] = "";
	char api_url[256] = "";
	char player_name[64] = "Spartan";

	int mission_best_diff[k_campaign_mission_count];
	uint32_t mission_legendary_best_sec[k_campaign_mission_count];
	bool mission_laso_done[k_campaign_mission_count];

	int mp_wins = 0;
	int mp_matches = 0;
	int dual_wield_kills = 0;
	int total_kills = 0;
	int total_deaths = 0;
	int total_assists = 0;

	std::set<std::string> achievements;

	std::thread worker;
	std::condition_variable cv;
	bool worker_started = false;
	bool worker_stop = false;
	bool flush_pending = false;
	std::string pending_url;
	std::string pending_payload;
};

static s_telemetry_state g_tel;

static std::string to_lower_str(char const *s)
{
	std::string out;
	if (!s) return out;
	for (size_t i = 0; s[i]; i++) out.push_back((char)tolower((unsigned char)s[i]));
	return out;
}

static std::string strip_scenario_basename(char const *raw)
{
	std::string s = to_lower_str(raw);
	size_t slash = s.find_last_of("\\/");
	if (slash != std::string::npos) s = s.substr(slash + 1);
	size_t dot = s.rfind(".map");
	if (dot != std::string::npos && dot + 4 == s.size()) s = s.substr(0, dot);
	return s;
}

static std::string json_escape(std::string const &s)
{
	std::string out;
	out.reserve(s.size() + 4);
	for (char c : s)
	{
		if (c == '\\' || c == '"') { out.push_back('\\'); out.push_back(c); }
		else if (c == '\n') out += "\\n";
		else if (c == '\r') out += "\\r";
		else if (c == '\t') out += "\\t";
		else if ((unsigned char)c >= 0x20) out.push_back(c);
	}
	return out;
}

static int mission_index_from_map(char const *map_name)
{
	std::string base = strip_scenario_basename(map_name);
	for (int i = 0; i < k_campaign_mission_count; i++)
	{
		if (base == k_campaign_missions[i].scenario || base == k_campaign_missions[i].key)
			return i;
	}
	return -1;
}

static void reset_locked()
{
	for (int i = 0; i < k_campaign_mission_count; i++)
	{
		g_tel.mission_best_diff[i] = -1;
		g_tel.mission_legendary_best_sec[i] = 0;
		g_tel.mission_laso_done[i] = false;
	}
	g_tel.mp_wins = 0;
	g_tel.mp_matches = 0;
	g_tel.dual_wield_kills = 0;
	g_tel.total_kills = 0;
	g_tel.total_deaths = 0;
	g_tel.total_assists = 0;
	g_tel.achievements.clear();
}

static void evaluate_campaign_rollups_locked()
{
	bool all_normal = true;
	bool all_heroic = true;
	bool all_legendary = true;
	bool all_laso = true;
	bool all_leg_timed = true;
	uint64_t leg_time_sum = 0;

	for (int i = 0; i < k_campaign_mission_count; i++)
	{
		int d = g_tel.mission_best_diff[i];
		if (d < 1) all_normal = false;
		if (d < 2) all_heroic = false;
		if (d < 3) all_legendary = false;
		if (!g_tel.mission_laso_done[i]) all_laso = false;
		if (d < 3 || g_tel.mission_legendary_best_sec[i] == 0)
		{
			all_leg_timed = false;
		}
		else
		{
			leg_time_sum += g_tel.mission_legendary_best_sec[i];
		}
	}

	if (all_normal) g_tel.achievements.insert("h2_normal");
	if (all_heroic) g_tel.achievements.insert("h2_heroic");
	if (all_legendary) g_tel.achievements.insert("h2_legendary");
	if (all_laso) g_tel.achievements.insert("h2_laso");
	if (all_leg_timed && leg_time_sum <= k_monopolized_max_seconds)
	{
		g_tel.achievements.insert("h2_monopolized");
	}
}

static std::string build_json_locked()
{
	std::string out;
	out.reserve(1024);
	out += "{";
	out += "\"action\":\"save_game_stats\",";
	out += "\"game_id\":\"faberh2\",";
	out += "\"player_name\":\"" + json_escape(g_tel.player_name) + "\",";
	char nums[256];
	snprintf(nums, sizeof(nums),
		"\"mp_wins\":%d,\"mp_matches\":%d,\"dual_wield_kills\":%d,"
		"\"kills\":%d,\"deaths\":%d,\"assists\":%d,",
		g_tel.mp_wins, g_tel.mp_matches, g_tel.dual_wield_kills,
		g_tel.total_kills, g_tel.total_deaths, g_tel.total_assists);
	out += nums;

	out += "\"missions\":{";
	bool first_m = true;
	for (int i = 0; i < k_campaign_mission_count; i++)
	{
		if (g_tel.mission_best_diff[i] < 0) continue;
		if (!first_m) out += ",";
		first_m = false;
		char mbuf[128];
		snprintf(mbuf, sizeof(mbuf), "\"%s\":{\"diff\":%d,\"leg_sec\":%u,\"laso\":%s}",
			k_campaign_missions[i].key,
			g_tel.mission_best_diff[i],
			(unsigned)g_tel.mission_legendary_best_sec[i],
			g_tel.mission_laso_done[i] ? "true" : "false");
		out += mbuf;
	}
	out += "},\"achievements\":[";
	bool first_a = true;
	for (std::string const &a : g_tel.achievements)
	{
		if (!first_a) out += ",";
		first_a = false;
		out += "\"" + json_escape(a) + "\"";
	}
	out += "]}";
	return out;
}

static bool extract_json_int(std::string const &json, char const *key, int *out_val)
{
	std::string needle = std::string("\"") + key + "\":";
	size_t pos = json.find(needle);
	if (pos == std::string::npos) return false;
	pos += needle.size();
	while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) pos++;
	if (pos >= json.size()) return false;
	*out_val = atoi(json.c_str() + pos);
	return true;
}

static bool parse_json_into_locked(std::string const &json)
{
	if (json.empty() || json.front() != '{') return false;
	reset_locked();

	int v = 0;
	if (extract_json_int(json, "mp_wins", &v) && v >= 0) g_tel.mp_wins = v;
	if (extract_json_int(json, "mp_matches", &v) && v >= 0) g_tel.mp_matches = v;
	if (extract_json_int(json, "dual_wield_kills", &v) && v >= 0) g_tel.dual_wield_kills = v;
	if (extract_json_int(json, "kills", &v) && v >= 0) g_tel.total_kills = v;
	if (extract_json_int(json, "deaths", &v) && v >= 0) g_tel.total_deaths = v;
	if (extract_json_int(json, "assists", &v) && v >= 0) g_tel.total_assists = v;

	for (int i = 0; i < k_campaign_mission_count; i++)
	{
		std::string needle = std::string("\"") + k_campaign_missions[i].key + "\":{";
		size_t pos = json.find(needle);
		if (pos == std::string::npos) continue;
		size_t end = json.find('}', pos);
		if (end == std::string::npos) continue;
		std::string sub = json.substr(pos, end - pos + 1);
		int d = -1, ls = 0;
		if (extract_json_int(sub, "diff", &d)) g_tel.mission_best_diff[i] = d;
		if (extract_json_int(sub, "leg_sec", &ls) && ls >= 0) g_tel.mission_legendary_best_sec[i] = (uint32_t)ls;
		if (sub.find("\"laso\":true") != std::string::npos) g_tel.mission_laso_done[i] = true;
	}

	size_t apos = json.find("\"achievements\":[");
	if (apos != std::string::npos)
	{
		size_t astart = json.find('[', apos);
		size_t aend = json.find(']', astart);
		if (astart != std::string::npos && aend != std::string::npos)
		{
			std::string arr = json.substr(astart + 1, aend - astart - 1);
			size_t cur = 0;
			while (cur < arr.size())
			{
				size_t q1 = arr.find('"', cur);
				if (q1 == std::string::npos) break;
				size_t q2 = arr.find('"', q1 + 1);
				if (q2 == std::string::npos) break;
				if (q2 > q1 + 1)
				{
					g_tel.achievements.insert(arr.substr(q1 + 1, q2 - q1 - 1));
				}
				cur = q2 + 1;
			}
		}
	}

	evaluate_campaign_rollups_locked();
	return true;
}

static bool save_file_locked(char const *path)
{
	if (!path || !path[0]) return false;
	std::string json = build_json_locked();
	FILE *f = fopen(path, "wb");
	if (!f) return false;
	size_t wrote = fwrite(json.data(), 1, json.size(), f);
	fclose(f);
	return wrote == json.size();
}

} // namespace

char const *oh2_telemetry_campaign_key_from_map(char const *map_name)
{
	int idx = mission_index_from_map(map_name);
	return (idx >= 0) ? k_campaign_missions[idx].key : nullptr;
}

static bool telemetry_url_allowed(char const *url)
{
	if (!url || !url[0]) return false;
	if (_strnicmp(url, "https://", 8) == 0) return true;
	if (_strnicmp(url, "http://127.0.0.1", 16) == 0 ||
		_strnicmp(url, "http://localhost", 16) == 0 ||
		_strnicmp(url, "http://[::1]", 12) == 0)
	{
		return true;
	}
	char allow_http[8] = "";
	DWORD an = GetEnvironmentVariableA("HALO_FABER_ALLOW_INSECURE_HTTP", allow_http, (DWORD)sizeof(allow_http));
	return (an == 1 && allow_http[0] == '1');
}

void oh2_telemetry_init(char const *user_dir, char const *api_url, char const *player_name)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	reset_locked();
	g_tel.save_path[0] = '\0';
	g_tel.api_url[0] = '\0';
	if (user_dir && user_dir[0])
	{
		snprintf(g_tel.save_path, sizeof(g_tel.save_path), "%s\\h2_telemetry.json", user_dir);
	}
	if (api_url && api_url[0] && telemetry_url_allowed(api_url))
	{
		snprintf(g_tel.api_url, sizeof(g_tel.api_url), "%s", api_url);
	}
	if (player_name && player_name[0])
	{
		snprintf(g_tel.player_name, sizeof(g_tel.player_name), "%s", player_name);
	}
	else
	{
		snprintf(g_tel.player_name, sizeof(g_tel.player_name), "Spartan");
	}
	if (g_tel.save_path[0])
	{
		FILE *f = fopen(g_tel.save_path, "rb");
		if (f)
		{
			fseek(f, 0, SEEK_END);
			long sz = ftell(f);
			fseek(f, 0, SEEK_SET);
			if (sz > 0 && sz <= 256 * 1024)
			{
				std::string buf((size_t)sz, '\0');
				size_t got = fread(&buf[0], 1, (size_t)sz, f);
				buf.resize(got);
				parse_json_into_locked(buf);
			}
			fclose(f);
		}
	}
	g_tel.initialized = true;
}

void oh2_telemetry_shutdown(void)
{
	std::thread worker_to_join;
	{
		std::lock_guard<std::mutex> lk(g_tel.mtx);
		if (g_tel.initialized && g_tel.save_path[0])
		{
			save_file_locked(g_tel.save_path);
		}
		g_tel.initialized = false;
		g_tel.worker_stop = true;
		g_tel.cv.notify_all();
		if (g_tel.worker_started && g_tel.worker.joinable())
		{
			worker_to_join = std::move(g_tel.worker);
			g_tel.worker_started = false;
		}
	}
	if (worker_to_join.joinable())
	{
		worker_to_join.join();
	}
}

void oh2_telemetry_reset(void)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	reset_locked();
}

void oh2_achievement_event_campaign_level_complete(char const *map_name, int difficulty, uint32_t duration_seconds, bool laso_active)
{
	int idx = mission_index_from_map(map_name);
	if (idx < 0) return;

	bool should_persist = false;
	{
		std::lock_guard<std::mutex> lk(g_tel.mtx);
		if (difficulty < 0) difficulty = 0;
		if (difficulty > 3) difficulty = 3;
		if (difficulty > g_tel.mission_best_diff[idx])
		{
			g_tel.mission_best_diff[idx] = difficulty;
		}
		if (difficulty >= 3 && duration_seconds > 0)
		{
			if (g_tel.mission_legendary_best_sec[idx] == 0 || duration_seconds < g_tel.mission_legendary_best_sec[idx])
			{
				g_tel.mission_legendary_best_sec[idx] = duration_seconds;
			}
		}
		if (laso_active && difficulty >= 3)
		{
			g_tel.mission_laso_done[idx] = true;
		}
		g_tel.achievements.insert(k_campaign_missions[idx].key);
		evaluate_campaign_rollups_locked();
		if (g_tel.save_path[0]) save_file_locked(g_tel.save_path);
		should_persist = (g_tel.api_url[0] != '\0');
	}
	if (should_persist) oh2_telemetry_flush_async();
}

void oh2_achievement_event_weapon_picked_up(char const *weapon_tag_name)
{
	std::string low = to_lower_str(weapon_tag_name);
	if (low.empty()) return;
	if (low.find("scarab") != std::string::npos)
	{
		bool unlocked_new = false;
		{
			std::lock_guard<std::mutex> lk(g_tel.mtx);
			auto res = g_tel.achievements.insert("h2_scarab_gun");
			unlocked_new = res.second;
			if (unlocked_new && g_tel.save_path[0]) save_file_locked(g_tel.save_path);
		}
		if (unlocked_new) oh2_telemetry_flush_async();
	}
}

void oh2_achievement_event_multiplayer_kill(char const *weapon_tag_name, bool dual_wielding, bool is_bxr_combo)
{
	(void)weapon_tag_name;
	bool unlocked_new = false;
	{
		std::lock_guard<std::mutex> lk(g_tel.mtx);
		g_tel.total_kills++;
		if (dual_wielding)
		{
			g_tel.dual_wield_kills++;
			if (g_tel.dual_wield_kills >= 100)
			{
				if (g_tel.achievements.insert("h2_dual_threat").second) unlocked_new = true;
			}
		}
		if (is_bxr_combo)
		{
			if (g_tel.achievements.insert("h2_bxr").second) unlocked_new = true;
		}
		if (unlocked_new && g_tel.save_path[0]) save_file_locked(g_tel.save_path);
	}
	if (unlocked_new) oh2_telemetry_flush_async();
}

void oh2_achievement_event_medal_received(char const *medal_key)
{
	std::string low = to_lower_str(medal_key);
	char const *ach = nullptr;
	if (low == "killtacular" || low == "h2_killtacular") ach = "h2_killtacular";
	else if (low == "extermination" || low == "h2_extermination") ach = "h2_extermination";
	else if (low == "running_riot" || low == "running riot" || low == "h2_running_riot") ach = "h2_running_riot";
	if (!ach) return;

	bool unlocked_new = false;
	{
		std::lock_guard<std::mutex> lk(g_tel.mtx);
		unlocked_new = g_tel.achievements.insert(ach).second;
		if (unlocked_new && g_tel.save_path[0]) save_file_locked(g_tel.save_path);
	}
	if (unlocked_new) oh2_telemetry_flush_async();
}

void oh2_achievement_event_multiplayer_match_complete(bool won, int kills, int deaths, int assists)
{
	bool should_flush = false;
	{
		std::lock_guard<std::mutex> lk(g_tel.mtx);
		g_tel.mp_matches++;
		if (won)
		{
			g_tel.mp_wins++;
			if (g_tel.mp_wins >= 100)
			{
				g_tel.achievements.insert("h2_wins_100");
			}
		}
		if (kills > 0) g_tel.total_kills += kills;
		if (deaths > 0) g_tel.total_deaths += deaths;
		if (assists > 0) g_tel.total_assists += assists;
		if (g_tel.save_path[0]) save_file_locked(g_tel.save_path);
		should_flush = (g_tel.api_url[0] != '\0');
	}
	if (should_flush) oh2_telemetry_flush_async();
}

bool oh2_telemetry_has_achievement(char const *key)
{
	if (!key || !key[0]) return false;
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return g_tel.achievements.find(key) != g_tel.achievements.end();
}

int oh2_telemetry_get_unlocked_count(void)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return (int)g_tel.achievements.size();
}

int oh2_telemetry_get_mp_wins(void)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return g_tel.mp_wins;
}

int oh2_telemetry_get_dual_wield_kills(void)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return g_tel.dual_wield_kills;
}

int oh2_telemetry_get_total_kills(void)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return g_tel.total_kills;
}

int oh2_telemetry_get_total_deaths(void)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return g_tel.total_deaths;
}

int oh2_telemetry_get_total_assists(void)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return g_tel.total_assists;
}

std::string oh2_telemetry_build_json(void)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return build_json_locked();
}

bool oh2_telemetry_save_file(char const *path)
{
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return save_file_locked(path);
}

bool oh2_telemetry_load_file(char const *path)
{
	if (!path || !path[0]) return false;
	FILE *f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz <= 0 || sz > 256 * 1024) { fclose(f); return false; }
	std::string buf((size_t)sz, '\0');
	size_t got = fread(&buf[0], 1, (size_t)sz, f);
	fclose(f);
	buf.resize(got);
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	return parse_json_into_locked(buf);
}

void oh2_telemetry_flush_async(void)
{
#if defined(OPENH2_UNIT_TEST)
	return;
#else
	if (oh2_faberlive_is_offline_mode()) return;
	std::lock_guard<std::mutex> lk(g_tel.mtx);
	if (!g_tel.api_url[0] || !telemetry_url_allowed(g_tel.api_url)) return;
	std::string url = g_tel.api_url;
	while (!url.empty() && url.back() == '/') url.pop_back();
	url += "/api/game_hubs";
	g_tel.pending_url = std::move(url);
	g_tel.pending_payload = build_json_locked();
	g_tel.flush_pending = true;
	if (!g_tel.worker_started)
	{
		g_tel.worker_stop = false;
		g_tel.worker_started = true;
		g_tel.worker = std::thread([]() {
			for (;;)
			{
				std::string u;
				std::string p;
				{
					std::unique_lock<std::mutex> wlk(g_tel.mtx);
					g_tel.cv.wait(wlk, []() { return g_tel.worker_stop || g_tel.flush_pending; });
					if (g_tel.worker_stop && !g_tel.flush_pending) break;
					u = std::move(g_tel.pending_url);
					p = std::move(g_tel.pending_payload);
					g_tel.flush_pending = false;
				}
				if (oh2_faberlive_is_offline_mode()) continue;
				oh2_http_response resp;
				bool ok = oh2_http_request(
					"POST",
					u.c_str(),
					"Content-Type: application/json\r\n",
					p.data(),
					p.size(),
					&resp,
					4000);
				if (ok)
				{
					port_log("halostats_telemetry: POST %s -> HTTP %d", u.c_str(), resp.status_code);
				}
			}
		});
	}
	g_tel.cv.notify_one();
#endif
}
