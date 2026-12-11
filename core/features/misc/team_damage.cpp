#include "../hud/hud.h"
#include "../oldhuds/oldhuds.h"
#include "misc.h"
#include "team_damage.h"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace
{
	namespace td = n_misc_impl::team_damage;

	struct state_t {
		td::Snapshot snap;
		double round_start = -1.0, last_hit = -1.0;
	};

	std::mutex s_mutex;
	state_t s_state;

	int limit( const char* name, const int fallback )
	{
		const int value = n_oldhuds::convar_int( name, fallback );
		return value > 0 ? value : fallback;
	}

	std::string pawn_name( C_BaseEntity* pawn )
	{
		const std::uint32_t* handle = n_hud::field< std::uint32_t >( pawn, "C_BasePlayerPawn", "m_hController" );
		C_BaseEntity* const controller = handle ? n_hud::from_handle( *handle ) : nullptr;
		const char* const name = n_hud::field< char >( controller, "CBasePlayerController", "m_iszPlayerName" );
		return name && *name ? std::string( name, strnlen( name, 128 ) ).substr( 0, 24 ) : std::string( "teammate" );
	}

	/* own hit on a living teammate, not self, not deathmatch */
	C_BaseEntity* team_victim( void* event )
	{
		C_BaseEntity* const local    = C_CSPlayerPawn::GetLocalPlayer( );
		C_BaseEntity* const attacker = n_hud::from_handle( n_hud::event_pawn( event, "attacker" ) );
		C_BaseEntity* const victim   = n_hud::from_handle( n_hud::event_pawn( event, "userid" ) );
		if ( !local || attacker != local || !victim || victim == local || n_oldhuds::convar_int( "mp_teammates_are_enemies", 0 ) )
			return nullptr;
		const int team = local->GetTeamNum( );
		return ( team == 2 || team == 3 ) && victim->GetTeamNum( ) == team ? victim : nullptr;
	}

	td::Victim& find_victim( const std::string& name )
	{
		for ( auto& v : s_state.snap.victims )
			if ( v.name == name )
				return v;
		return s_state.snap.victims.emplace_back( td::Victim{ name } );
	}
}

void n_misc_impl::team_damage::on_event( void* event, const char* name )
{
	if ( !event || !name )
		return;

	if ( !std::strcmp( name, "round_announce_match_start" ) || !std::strcmp( name, "begin_new_match" ) )
		return reset( );

	if ( !std::strcmp( name, "round_start" ) ) {
		std::scoped_lock lock( s_mutex );
		s_state.snap.round_damage = 0;
		s_state.round_start       = -1.0;
		return;
	}
	/* m_fRoundStartTime = freeze end: the spawn window starts here */
	if ( !std::strcmp( name, "round_freeze_end" ) ) {
		std::scoped_lock lock( s_mutex );
		s_state.round_start = n_hud::now_seconds( );
		return;
	}

	const bool hurt = !std::strcmp( name, "player_hurt" );
	if ( !hurt && std::strcmp( name, "player_death" ) )
		return;

	C_BaseEntity* const victim = team_victim( event );
	if ( !victim )
		return;
	const std::string victim_name = pawn_name( victim );

	if ( !hurt ) {
		std::scoped_lock lock( s_mutex );
		find_victim( victim_name ).kills++;
		s_state.snap.kills++;
		return;
	}

	/* dmg_health is not capped by the teammate's health: the server sums the same uncapped value */
	const int damage = n_hud::event_int( event, "dmg_health" );
	if ( damage <= 0 )
		return;

	Limits limits;
	limits.kick          = limit( "mp_td_dmgtokick", limits.kick );
	limits.warn          = limit( "mp_td_dmgtowarn", limits.warn );
	limits.spawn_damage  = limit( "mp_td_spawndmgthreshold", limits.spawn_damage );
	limits.spawn_seconds = static_cast< float >( limit( "mp_spawnprotectiontime", static_cast< int >( limits.spawn_seconds ) ) );

	std::scoped_lock lock( s_mutex );
	find_victim( victim_name ).damage += damage;
	s_state.snap.limits = limits;
	s_state.snap.total += damage;
	s_state.snap.round_damage += damage;
	s_state.snap.last_hit_damage = damage;
	s_state.last_hit             = n_hud::now_seconds( );
}

void n_misc_impl::team_damage::on_paint( )
{
	CCSPlayerController* const controller = CCSPlayerController::GetLocalPlayer( );
	const int team = controller ? reinterpret_cast< C_BaseEntity* >( controller )->GetTeamNum( ) : 0;
	const bool in_game = controller && Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && ( team == 2 || team == 3 ) &&
	                     !n_oldhuds::convar_int( "mp_teammates_are_enemies", 0 );
	const char* const name = in_game ? n_hud::field< char >( controller, "CBasePlayerController", "m_iszPlayerName" ) : nullptr;

	std::scoped_lock lock( s_mutex );
	s_state.snap.in_game    = in_game;
	s_state.snap.local_name = name ? std::string( name, strnlen( name, 128 ) ).substr( 0, 24 ) : std::string( );
}

void n_misc_impl::team_damage::reset( )
{
	std::scoped_lock lock( s_mutex );
	s_state = { };
}

n_misc_impl::team_damage::Snapshot n_misc_impl::team_damage::read_snapshot( )
{
	state_t state;
	{
		std::scoped_lock lock( s_mutex );
		state = s_state;
	}
	Snapshot& snap = state.snap;

	std::sort( snap.victims.begin( ), snap.victims.end( ), []( const Victim& a, const Victim& b ) { return a.damage > b.damage; } );
	if ( snap.victims.size( ) > 6 )
		snap.victims.resize( 6 );

	const double now = n_hud::now_seconds( );
	if ( state.round_start > 0.0 && now - state.round_start < snap.limits.spawn_seconds && snap.round_damage > 0 )
		snap.warning = Warning::spawn;
	else if ( snap.total > snap.limits.warn )
		snap.warning = Warning::danger;
	else if ( state.last_hit > 0.0 && now - state.last_hit < 4.0 )
		snap.warning = Warning::recent;
	return snap;
}
