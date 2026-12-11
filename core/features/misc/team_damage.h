#pragma once
#include <string>
#include <vector>

/* amphs team damage: own damage on teammates this match vs the server kick limits */
namespace n_misc_impl::team_damage
{
	/* matchmaking tk limit, server check not found ( amphs ) */
	constexpr int kill_limit = 3;

	enum class Warning { none, spawn, danger, recent };

	/* server.dll defaults: mp_td_dmgtokick / mp_td_dmgtowarn / mp_td_spawndmgthreshold / mp_spawnprotectiontime */
	struct Limits {
		int kick = 300, warn = 200, spawn_damage = 50;
		float spawn_seconds = 5.f;
	};

	struct Victim {
		std::string name;
		int damage = 0;
		int kills  = 0;
	};

	struct Snapshot {
		bool in_game = false;
		std::string local_name;
		int total = 0, kills = 0, round_damage = 0, last_hit_damage = 0;
		Limits limits;
		std::vector< Victim > victims;
		Warning warning = Warning::none;
	};

	/* game thread */
	void on_event( void* event, const char* name );
	void on_paint( );
	void reset( );
	/* any thread: victims sorted by damage, max 6 */
	Snapshot read_snapshot( );
}
