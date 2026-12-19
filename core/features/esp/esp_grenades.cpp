#define NOMINMAX
#include "esp.h"
#include "vp_grenade.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu_deps.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"

#include <Windows.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

bool view_is_mirroring( );               // view.cpp
void view_screen_size( float& w, float& h ); // view.cpp
float view_overlay_x( float x );         // view.cpp

/* grenade path ( held, pin pulled ), live trajectories ( he / molotov in flight ) and proximity warning: botox csgo grenade_path /
   grenade_live look, cs2 physics = velocity projectile.trajectory ( hull 2, gravity 0.4, elasticity 0.45, player pass-through ) */
namespace
{
	constexpr float k_tick              = 1.f / 64.f;
	constexpr float k_gravity_scale     = 0.4f;
	constexpr float k_elasticity        = 0.45f;
	constexpr float k_hull              = 2.f;
	constexpr float k_forward_offset    = 22.f;
	constexpr float k_pull_back         = 6.f;
	constexpr float k_velocity_inherit  = 1.25f;
	constexpr float k_stop_speed_sq     = 400.f;
	constexpr float k_steep_speed_sq    = 96000.f;
	constexpr float k_steep_normal_z    = 0.7f;
	constexpr int k_max_ticks           = 64 * 20;
	constexpr int k_max_bounces         = 20;
	constexpr int k_thrower_skip_ticks  = 18;
	constexpr float k_player_hit_frac   = 0.7f;
	constexpr float k_player_dampen_dot = 0.5f;
	constexpr float k_pass_player_nudge = 3.5f;
	constexpr std::uint64_t k_mask      = 0x2000c3001ull | 0x001c3003ull;
	constexpr float k_warning_range     = 400.f;
	constexpr float k_smoke_radius      = 166.f;
	constexpr float k_generic_radius    = 115.f;

	enum e_kind : int { kind_none = 0, kind_he, kind_flash, kind_smoke, kind_molotov, kind_decoy };

	float dot( const Vector3D& a, const Vector3D& b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }

	template< typename T >
	T read_field( const void* base, const char* cls, const char* field, const T fallback = T{ } )
	{
		if ( !base )
			return fallback;
		const std::uint32_t off = SchemaManager::GetOffset( cls, field );
		if ( !off )
			return fallback;
		return *reinterpret_cast< const T* >( reinterpret_cast< std::uintptr_t >( base ) + off );
	}

	const char* class_name( C_BaseEntity* entity )
	{
		const CSchemaClassBinding* const binding = entity ? entity->GetSchemaClassBinding( ) : nullptr;
		return binding ? binding->szName : nullptr;
	}

	/* FindVar walks every convar: one lookup per name */
	float cvar_float( const char* name, const float fallback )
	{
		static std::unordered_map< std::string, CConVar* > cache;
		auto it = cache.find( name );
		if ( it == cache.end( ) )
			it = cache.emplace( name, Interfaces::pConVar ? Interfaces::pConVar->FindVar( name ) : nullptr ).first;
		const CConVar* const c = it->second;
		if ( !c )
			return fallback;
		switch ( c->nType ) {
		case 0: return c->value.i1 ? 1.f : 0.f;
		case 1: return static_cast< float >( c->value.i16 );
		case 2: return static_cast< float >( c->value.u16 );
		case 3: return static_cast< float >( c->value.i32 );
		case 4: return static_cast< float >( c->value.u32 );
		case 7: return std::isfinite( c->value.fl ) ? c->value.fl : fallback;
		case 8: return static_cast< float >( c->value.db );
		default: return fallback;
		}
	}

	e_kind kind_of_weapon( const char* name )
	{
		if ( !name )
			return kind_none;
		if ( !std::strcmp( name, "weapon_hegrenade" ) )
			return kind_he;
		if ( !std::strcmp( name, "weapon_flashbang" ) )
			return kind_flash;
		if ( !std::strcmp( name, "weapon_smokegrenade" ) )
			return kind_smoke;
		if ( !std::strcmp( name, "weapon_molotov" ) || !std::strcmp( name, "weapon_incgrenade" ) )
			return kind_molotov;
		if ( !std::strcmp( name, "weapon_decoy" ) )
			return kind_decoy;
		return kind_none;
	}

	e_kind kind_of_projectile( const char* cls )
	{
		if ( !cls )
			return kind_none;
		if ( !std::strcmp( cls, "C_HEGrenadeProjectile" ) )
			return kind_he;
		if ( !std::strcmp( cls, "C_FlashbangProjectile" ) )
			return kind_flash;
		if ( !std::strcmp( cls, "C_SmokeGrenadeProjectile" ) )
			return kind_smoke;
		if ( !std::strcmp( cls, "C_MolotovProjectile" ) )
			return kind_molotov;
		if ( !std::strcmp( cls, "C_DecoyProjectile" ) )
			return kind_decoy;
		return kind_none;
	}

	/* effect started = the projectile is spent */
	bool detonated( C_BaseEntity* entity, const e_kind kind )
	{
		switch ( kind ) {
		case kind_he:
		case kind_flash: return read_field< int >( entity, "C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin" ) > 0;
		case kind_smoke: return read_field< int >( entity, "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin" ) > 0;
		case kind_decoy: return read_field< int >( entity, "C_DecoyProjectile", "m_nDecoyShotTick" ) > 0;
		default: return false;
		}
	}

	/* ---- traces ---- */
	struct hull_hit_t {
		bool hit = false;
		Vector3D end{ }, normal{ };
		float fraction       = 1.f;
		C_BaseEntity* entity = nullptr;
	};

	bool seh_trace( const Vector3D& from, const Vector3D& to, CRay* ray, CTraceFilter* filter, CGameTrace* out )
	{
		__try {
			return TraceManager::TraceShape( from, to, ray, filter, out );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	hull_hit_t trace( const Vector3D& from, const Vector3D& to, C_BaseEntity* skip, const bool hull, const std::uint64_t mask = k_mask )
	{
		CHullRay ray{ };
		if ( hull ) {
			ray.Mins = Vector3D( -k_hull, -k_hull, -k_hull );
			ray.Maxs = Vector3D( k_hull, k_hull, k_hull );
			ray.Type = 2;
		}
		CTraceFilter filter{ reinterpret_cast< C_CSPlayerPawn* >( skip ), mask, 4, 7 };
		CGameTrace result{ };
		hull_hit_t out;
		out.end = to;
		if ( !seh_trace( from, to, reinterpret_cast< CRay* >( &ray ), &filter, &result ) || result.Fraction >= 1.f )
			return out;
		out.hit      = true;
		out.end      = result.End;
		out.normal   = result.Normal;
		out.fraction = result.Fraction;
		out.entity   = result.Entity;
		return out;
	}

	bool is_player_pawn( C_BaseEntity* entity )
	{
		const char* const cls = class_name( entity );
		return cls && !std::strcmp( cls, "C_CSPlayerPawn" );
	}

	/* the game's grenade does not collide with player hulls: walk through them, stop on world */
	hull_hit_t trace_segment( const Vector3D& from, const Vector3D& to, C_BaseEntity* thrower, const int tick )
	{
		C_BaseEntity* const skip = tick < k_thrower_skip_ticks ? thrower : nullptr;
		Vector3D cursor          = from;
		for ( int pass = 0; pass < 16; ++pass ) {
			const Vector3D rest = to - cursor;
			const float len     = rest.Length( );
			if ( len < 1e-5f )
				break;
			hull_hit_t hit = trace( cursor, to, skip, true );
			if ( !hit.hit )
				return hit;
			if ( is_player_pawn( hit.entity ) ) {
				cursor = hit.end + rest * ( k_pass_player_nudge / len );
				continue;
			}
			// fraction of the whole segment, not of the piece after the last player ( slide time uses it )
			const float total = ( to - from ).Length( );
			if ( pass > 0 && total > 1e-5f )
				hit.fraction = std::clamp( 1.f - ( to - hit.end ).Length( ) / total, 0.f, 1.f );
			return hit;
		}
		hull_hit_t none;
		none.end = cursor; // passes used up: stay put, never jump through whatever lies past the players
		return none;
	}

	/* ---- simulation ---- */
	struct sim_t {
		std::vector< Vector3D > points{ }; // one per tick, [ 0 ] = start
		std::vector< Vector3D > bounces{ };
		Vector3D end{ };
		int end_tick = -1;
		bool valid   = false;
	};

	struct sim_params_t {
		e_kind kind          = kind_none;
		float gravity        = 320.f;
		float molotov_slope  = 0.866f;
		float molotov_time   = 2.f;
	};

	sim_params_t params_for( const e_kind kind )
	{
		sim_params_t p;
		p.kind          = kind;
		p.gravity       = cvar_float( "sv_gravity", 800.f ) * k_gravity_scale;
		p.molotov_slope = std::cos( cvar_float( "weapon_molotov_maxdetonateslope", 30.f ) * 3.14159265f / 180.f );
		p.molotov_time  = cvar_float( "molotov_throw_detonate_time", 2.f );
		return p;
	}

	Vector3D clip_velocity( const Vector3D& v, const Vector3D& n )
	{
		const float back = dot( v, n ) * 2.f;
		Vector3D out( v.x - n.x * back, v.y - n.y * back, v.z - n.z * back );
		if ( std::fabs( out.x ) < 0.1f )
			out.x = 0.f;
		if ( std::fabs( out.y ) < 0.1f )
			out.y = 0.f;
		if ( std::fabs( out.z ) < 0.1f )
			out.z = 0.f;
		return out;
	}

	bool should_detonate( const sim_params_t& p, const Vector3D& vel, const int tick )
	{
		switch ( p.kind ) {
		case kind_smoke:
		case kind_decoy: {
			const float threshold = p.kind == kind_decoy ? 0.2f : 0.1f;
			return std::hypot( vel.x, vel.y ) < threshold && tick % static_cast< int >( 0.2f / k_tick ) == 0;
		}
		case kind_molotov: return static_cast< float >( tick ) * k_tick > p.molotov_time;
		case kind_flash:
		case kind_he: return static_cast< float >( tick - 8 ) * k_tick > 1.5f;
		default: return false;
		}
	}

	/* velocity resolve_collision: molotov sticks on flat ground, else clip x elasticity, steep-bounce damping, slide the rest of the tick */
	void resolve_collision( const sim_params_t& p, const hull_hit_t& hit, Vector3D& pos, Vector3D& vel, C_BaseEntity* thrower, const int tick, bool& impact )
	{
		impact = false;
		if ( p.kind == kind_molotov && ( hit.normal.z >= p.molotov_slope || dot( vel, vel ) < k_stop_speed_sq ) ) {
			impact = true;
			vel    = Vector3D( );
			return;
		}

		Vector3D next = clip_velocity( vel, hit.normal ) * k_elasticity;

		if ( hit.entity && !is_player_pawn( hit.entity ) ) {
			const int health = read_field< int >( hit.entity, "C_BaseEntity", "m_iHealth" );
			if ( health > 0 && health <= 100 && hit.fraction > k_player_hit_frac && dot( next, next ) > k_steep_speed_sq ) {
				const float along = dot( next.Normalize( ), hit.normal );
				if ( along > k_player_dampen_dot )
					next = next * ( ( 1.f - along ) + 0.5f );
			}
		}

		if ( hit.normal.z > k_steep_normal_z && dot( next, next ) > k_steep_speed_sq ) {
			const float along = dot( next.Normalize( ), hit.normal );
			if ( along > 0.5f )
				next = next * ( 1.5f - along );
		}

		if ( dot( next, next ) < k_stop_speed_sq ) {
			vel = Vector3D( );
			return;
		}
		vel = next;

		const float remaining = 1.f - hit.fraction;
		if ( remaining > 0.f )
			pos = trace_segment( pos, pos + next * ( remaining * k_tick ), thrower, tick ).end;
	}

	void simulate( const sim_params_t& p, Vector3D pos, Vector3D vel, C_BaseEntity* thrower, sim_t& out )
	{
		out = { };
		out.points.reserve( 256 );
		int bounces = 0;
		for ( int tick = 0; tick < k_max_ticks; ++tick ) {
			out.points.push_back( pos );

			const float new_z = vel.z - p.gravity * k_tick;
			const Vector3D move( vel.x * k_tick, vel.y * k_tick, ( vel.z + new_z ) * 0.5f * k_tick );
			vel.z = new_z;

			const hull_hit_t hit = trace_segment( pos, pos + move, thrower, tick );
			pos                  = hit.end;

			bool impact = false;
			if ( hit.hit ) {
				++bounces;
				out.bounces.push_back( pos );
				resolve_collision( p, hit, pos, vel, thrower, tick, impact );
			}

			// only after touching something: the top of a straight-up throw is slow too
			const bool stopped = bounces > 0 && std::fabs( vel.x ) < 20.f && std::fabs( vel.y ) < 20.f && dot( vel, vel ) < k_stop_speed_sq;
			if ( impact || should_detonate( p, vel, tick ) || bounces > k_max_bounces || stopped ) {
				out.end_tick = tick;
				out.end      = pos;
				break;
			}
		}
		if ( out.end_tick >= 0 && !out.points.empty( ) && ( out.points.back( ) - out.end ).Length( ) > 1.f )
			out.points.push_back( out.end );
		out.valid = out.end_tick >= 0 && out.points.size( ) >= 2;
	}

	/* ---- projection ---- */
	bool w2s( const Vector3D& world, ImVec2& out )
	{
		Vector2D s{ };
		if ( !Math::WorldToScreen( world, s ) )
			return false;
		out = ImVec2( s.x, s.y );
		return true;
	}

	/* botox csgo draw_warning: |w| projection, behind = bottom edge, clamped 50 px inside the screen */
	ImVec2 w2s_clamped( const Vector3D& p )
	{
		static float( *view )[ 4 ][ 4 ] = reinterpret_cast< float( * )[ 4 ][ 4 ] >(
			Utils::Memory::RelativeAddress( Utils::Memory::SignatureScan( "client.dll", "48 8D 0D ? ? ? ? 48 89 44 24 ? 48 89 4C 24 ? 4C 8D 0D" ), 3, 7 ) );
		float sw = 0.f, sh = 0.f;
		view_screen_size( sw, sh );
		if ( !view )
			return ImVec2( sw * 0.5f, sh * 0.5f );
		const auto& m = *view;
		const float w = m[ 3 ][ 0 ] * p.x + m[ 3 ][ 1 ] * p.y + m[ 3 ][ 2 ] * p.z + m[ 3 ][ 3 ];
		if ( w == 0.f )
			return ImVec2( sw * 0.5f, sh * 0.5f );
		const float inv = 1.f / std::fabs( w );
		float x         = ( m[ 0 ][ 0 ] * p.x + m[ 0 ][ 1 ] * p.y + m[ 0 ][ 2 ] * p.z + m[ 0 ][ 3 ] ) * inv;
		float y         = ( m[ 1 ][ 0 ] * p.x + m[ 1 ][ 1 ] * p.y + m[ 1 ][ 2 ] * p.z + m[ 1 ][ 3 ] ) * inv;
		x               = sw * 0.5f + x * sw * 0.5f;
		y               = w < 0.f ? sh : sh * 0.5f - y * sh * 0.5f;
		if ( view_is_mirroring( ) )
			x = sw - x;
		return ImVec2( view_overlay_x( std::clamp( x, 50.f, ( std::max )( 50.f, sw - 50.f ) ) ), std::clamp( y, 50.f, ( std::max )( 50.f, sh - 50.f ) ) );
	}

	void push_polyline( std::vector< n_esp::esp_draw_cmd_t >& out, const Vector3D& first, const std::vector< Vector3D >& points, const std::size_t from,
	                    const std::uint32_t col, const float thickness )
	{
		ImVec2 prev{ };
		bool has_prev = w2s( first, prev );
		for ( std::size_t i = from; i < points.size( ); ++i ) {
			ImVec2 s{ };
			if ( !w2s( points[ i ], s ) ) {
				has_prev = false;
				continue;
			}
			if ( has_prev )
				n_esp::push_line( out, prev, s, col, thickness );
			prev     = s;
			has_prev = true;
		}
	}

	/* Mori RenderTrajectory glow: 6 widening layers, alpha fades along the path */
	void push_glow( std::vector< n_esp::esp_draw_cmd_t >& out, const Vector3D& first, const std::vector< Vector3D >& points, const std::size_t from,
	                const std::uint32_t col, const float thickness, const float intensity )
	{
		if ( intensity <= 0.f || from > points.size( ) )
			return;
		std::vector< ImVec2 > screen;
		std::vector< bool > valid;
		screen.reserve( points.size( ) - from + 1 );
		ImVec2 s{ };
		valid.push_back( w2s( first, s ) );
		screen.push_back( s );
		for ( std::size_t i = from; i < points.size( ); ++i ) {
			valid.push_back( w2s( points[ i ], s ) );
			screen.push_back( s );
		}
		const std::size_t count = screen.size( );
		if ( count < 2 )
			return;
		constexpr int k_layers       = 6;
		constexpr float k_max_spread = 6.f;
		for ( int layer = k_layers; layer >= 1; --layer ) {
			const float layer_t   = static_cast< float >( layer ) / k_layers;
			const float width     = thickness + k_max_spread * intensity * layer_t * 2.f;
			const float alpha_mul = intensity * 0.18f * std::pow( 1.f - layer_t, 2.4f );
			for ( std::size_t i = 1; i < count; ++i ) {
				if ( !valid[ i - 1 ] || !valid[ i ] )
					continue;
				const float t = static_cast< float >( i ) / static_cast< float >( count - 1 );
				const float a = ( 1.f - t * 0.5f ) * alpha_mul;
				if ( a <= 0.001f )
					continue;
				n_esp::push_line( out, screen[ i - 1 ], screen[ i ], ( col & ~IM_COL32_A_MASK ) | ( static_cast< std::uint32_t >( a * 255.f ) << IM_COL32_A_SHIFT ), width );
			}
		}
	}

	/* Mori ComputeDamageAtEndpoint: he only, gauss sigma 116.6 in 350u, armour 0.6 / overflow, clamped to health */
	int mori_he_damage( const Vector3D& end, C_CSPlayerPawn* pawn )
	{
		if ( !pawn || pawn->GetHealth( ) <= 0 || !pawn->GetSceneNode( ) )
			return 0;
		const Vector3D center = pawn->GetSceneNode( )->GetAbsOrigin( ) + Vector3D( 0.f, 0.f, 36.f );
		const float distance  = ( center - end ).Length( );
		if ( distance > 350.f )
			return 0;
		const hull_hit_t los = trace( end + Vector3D( 0.f, 0.f, 2.f ), center, nullptr, false, 0x1C3003ull );
		if ( los.hit && los.fraction < 0.97f && los.entity != pawn )
			return 0;
		constexpr float sigma = 116.6f;
		float damage          = 99.f * std::exp( -( distance * distance ) / ( 2.f * sigma * sigma ) );
		const int armor       = pawn->GetArmor( );
		if ( armor > 0 ) {
			const float to_health = damage * 0.6f;
			damage                = damage - to_health <= static_cast< float >( armor ) ? to_health : damage - static_cast< float >( armor );
		}
		return std::clamp( static_cast< int >( damage ), 0, pawn->GetHealth( ) );
	}

	bool is_enemy( C_BaseEntity* pawn, C_CSPlayerPawn* local )
	{
		return pawn->GetTeamNum( ) != local->GetTeamNum( ) || cvar_float( "mp_teammates_are_enemies", 0.f ) != 0.f;
	}

	/* best damage on a live, non-dormant enemy; -1 = none hit */
	int best_enemy_damage( const Vector3D& end, C_CSPlayerPawn* local )
	{
		int best = -1;
		for ( const auto& entry : Cache::GetEntitiesFromCache( ) ) {
			C_BaseEntity* const e = entry.pBaseEntity;
			if ( !e || e == local || std::strcmp( entry.ClassName, "C_CSPlayerPawn" ) != 0 || e->GetHealth( ) <= 0 || !e->GetSceneNode( ) || !is_enemy( e, local ) ||
			     read_field< bool >( e->GetSceneNode( ), "CGameSceneNode", "m_bDormant" ) )
				continue;
			const int dmg = mori_he_damage( end, reinterpret_cast< C_CSPlayerPawn* >( e ) );
			if ( dmg > 0 && dmg > best )
				best = dmg;
		}
		return best;
	}

	/* Mori RenderDamagePrediction: "N HP" under the crosshair, local hit in damage colour, else best enemy in safe colour */
	void draw_predict_damage( std::vector< n_esp::esp_draw_cmd_t >& out, const Vector3D& end, C_CSPlayerPawn* local )
	{
		const int local_damage = mori_he_damage( end, local );
		const int enemy_damage = ( std::max )( 0, best_enemy_damage( end, local ) );
		if ( local_damage <= 0 && enemy_damage <= 0 )
			return;
		const bool local_lethal = local_damage > 0 && local_damage >= local->GetHealth( );
		int shown               = 0;
		c_color color{ };
		if ( local_lethal || ( local_damage >= enemy_damage && local_damage > 0 ) ) {
			shown = local_damage;
			color = GET_VARIABLE( g_variables.m_grenade_predict_damage_color, c_color );
		} else if ( enemy_damage > local_damage ) {
			shown = enemy_damage;
			color = GET_VARIABLE( g_variables.m_grenade_predict_damage_safe_color, c_color );
		}
		if ( shown <= 0 )
			return;
		static constexpr int k_fonts[ 3 ] = { n_esp::esp_font_small, n_esp::esp_font_bold, n_esp::esp_font_text }; // pixel / bold / default
		const int font = k_fonts[ std::clamp( GET_VARIABLE( g_variables.m_grenade_predict_damage_font, int ), 0, 2 ) ];
		const std::string text = std::to_string( shown ) + " HP";
		float sw = 0.f, sh = 0.f;
		view_screen_size( sw, sh );
		const ImVec2 size      = n_esp::measure_text( font, text.c_str( ) );
		const std::uint32_t c  = color.get_u32( );
		const std::uint32_t a  = ( c >> IM_COL32_A_SHIFT ) & 0xFF;
		n_esp::push_text( out, font, ImVec2( std::floor( sw * 0.5f - size.x * 0.5f ), std::floor( sh * 0.5f + 35.f ) ), text, c,
		                  IM_COL32( 0, 0, 0, static_cast< int >( a * 0.85f ) ), 1 );
	}

	/* ---- held grenade path ---- */
	float g_last_throw = -1.f;

	struct held_t {
		Vector3D origin{ }, velocity{ };
		e_kind kind = kind_none;
		sim_t sim{ };
	} g_held{ };

	void* weapon_vdata( C_BaseEntity* weapon )
	{
		static const std::uint32_t subclass = SchemaManager::GetOffset( "C_BaseEntity", "m_nSubclassID" );
		if ( !weapon || !subclass )
			return nullptr;
		void* const vdata = *reinterpret_cast< void** >( reinterpret_cast< std::uintptr_t >( weapon ) + subclass + 8 );
		return vdata && !IsBadReadPtr( vdata, 0x900 ) ? vdata : nullptr;
	}

	void draw_held_path( C_CSPlayerPawn* local, std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		auto* const services = local->GetWeaponServices( );
		C_BaseEntity* const weapon = services && services->GetWeaponHandle( ).IsValid( ) ? EntitySystem::GetEntityByHandle( services->GetWeaponHandle( ) ) : nullptr;
		void* const vdata          = weapon_vdata( weapon );
		const char* const* name    = vdata ? reinterpret_cast< const char* const* >( reinterpret_cast< std::uintptr_t >( vdata ) +
		                                                                           SchemaManager::GetOffset( "CCSWeaponBaseVData", "m_szName" ) )
		                                   : nullptr;
		const e_kind kind = name && *name && !IsBadStringPtrA( *name, 64 ) ? kind_of_weapon( *name ) : kind_none;
		if ( kind == kind_none || !Interfaces::pCSGOInput )
			return;

		/* Mori RenderPreview: hidden while the throw runs and 0.75 s after it unless the pin is pulled again; pin pulled only = botox csgo look */
		const bool pin         = read_field< bool >( weapon, "C_BaseCSGrenade", "m_bPinPulled" );
		const float throw_time = read_field< float >( weapon, "C_BaseCSGrenade", "m_fThrowTime" );
		if ( throw_time > 0.f ) {
			g_last_throw = GlobalVars::CurTime( );
			return;
		}
		if ( !pin && ( GET_VARIABLE( g_variables.m_grenade_path_pin_pulled_only, bool ) ||
		               ( g_last_throw >= 0.f && GlobalVars::CurTime( ) - g_last_throw >= 0.f && GlobalVars::CurTime( ) - g_last_throw < 0.75f ) ) )
			return;

		const Vector3D* const view = local->ViewAngles( );
		if ( !view )
			return;

		float strength = 1.f;
		if ( pin ) {
			strength = std::clamp( read_field< float >( weapon, "C_BaseCSGrenade", "m_flThrowStrength", 1.f ), 0.f, 1.f );
			if ( std::fabs( strength - 0.5f ) <= 0.1f )
				strength = 0.5f;
		}

		float pitch = std::remainder( view->x, 360.f );
		pitch -= ( 90.f - std::fabs( pitch ) ) * 10.f / 90.f;
		constexpr float k_rad = 3.14159265f / 180.f;
		const Vector3D forward( std::cos( pitch * k_rad ) * std::cos( view->y * k_rad ), std::cos( pitch * k_rad ) * std::sin( view->y * k_rad ),
		                        -std::sin( pitch * k_rad ) );

		Vector3D eye = local->GetEyePosition( );
		eye.z += strength * 12.f - 12.f;
		const Vector3D origin = trace( eye, eye + forward * k_forward_offset, local, true ).end - forward * k_pull_back;

		const float throw_velocity = std::clamp( read_field< float >( vdata, "CCSWeaponBaseVData", "m_flThrowVelocity", 750.f ) * 0.9f, 15.f, 750.f );
		Vector3D velocity          = forward * ( ( strength * 0.7f + 0.3f ) * throw_velocity ) + local->GetAbsVelocity( ) * k_velocity_inherit;

		/* velocity render_preview straight throw: keep only the inherit part along the throw ( the cmd angle fix cancels the rest ) */
		if ( GET_VARIABLE( g_variables.m_grenade_straight_throw, bool ) ) {
			const Vector3D player = local->GetAbsVelocity( );
			if ( dot( player, player ) >= 1.f ) {
				velocity              = velocity - player * k_velocity_inherit;
				const float len       = velocity.Length( );
				if ( len > 1e-4f ) {
					const Vector3D dir = velocity * ( 1.f / len );
					velocity           = velocity + dir * dot( player * k_velocity_inherit, dir );
				}
			}
		}

		if ( kind != g_held.kind || ( origin - g_held.origin ).Length( ) > 0.05f || ( velocity - g_held.velocity ).Length( ) > 0.05f ) {
			g_held.kind     = kind;
			g_held.origin   = origin;
			g_held.velocity = velocity;
			simulate( params_for( kind ), origin, velocity, local, g_held.sim );
		}
		const sim_t& sim = g_held.sim;
		if ( !sim.valid )
			return;

		/* Mori trajectory hit colour / velocity will deal damage held colour: he end point reaches an enemy */
		const bool hits_enemy          = kind == kind_he && best_enemy_damage( sim.end, local ) > 0;
		const std::uint32_t line_col   = GET_VARIABLE( hits_enemy ? g_variables.m_grenade_path_hit_color : g_variables.m_grenade_path_color, c_color ).get_u32( );
		const std::uint32_t bounce_col = GET_VARIABLE( g_variables.m_grenade_path_bounce_color, c_color ).get_u32( );
		const std::uint32_t det_col    = GET_VARIABLE( g_variables.m_grenade_path_detonate_color, c_color ).get_u32( );
		const float thickness          = GET_VARIABLE( g_variables.m_grenade_path_thickness, float );

		if ( GET_VARIABLE( g_variables.m_grenade_path_glow, bool ) )
			push_glow( out, sim.points[ 0 ], sim.points, 1, line_col, thickness, std::clamp( GET_VARIABLE( g_variables.m_grenade_path_glow_strength, float ), 0.f, 1.f ) );
		push_polyline( out, sim.points[ 0 ], sim.points, 1, line_col, thickness );
		if ( kind == kind_he && GET_VARIABLE( g_variables.m_grenade_predict_damage, bool ) )
			draw_predict_damage( out, sim.end, local );
		for ( const Vector3D& b : sim.bounces ) {
			ImVec2 s{ };
			if ( w2s( b, s ) )
				n_esp::push_rect_filled( out, ImVec2( s.x - 2.f, s.y - 2.f ), ImVec2( s.x + 2.f, s.y + 2.f ), bounce_col );
		}

		ImVec2 det{ };
		if ( w2s( sim.end, det ) ) {
			n_esp::esp_draw_cmd_t c;
			c.type   = n_esp::e_cmd_type::circle_filled;
			c.p1     = det;
			c.radius = 3.f;
			c.col1   = det_col;
			out.push_back( c );
		}

		if ( !GET_VARIABLE( g_variables.m_grenade_path_radius, bool ) )
			return;
		const float radius = kind == kind_smoke ? k_smoke_radius : k_generic_radius;
		constexpr int k_segments = 32;
		ImVec2 last{ };
		bool has_last = false;
		for ( int i = 0; i <= k_segments; ++i ) {
			const float a = 6.2831853f * static_cast< float >( i ) / k_segments;
			ImVec2 s{ };
			if ( !w2s( Vector3D( sim.end.x + std::cos( a ) * radius, sim.end.y + std::sin( a ) * radius, sim.end.z ), s ) ) {
				has_last = false;
				continue;
			}
			if ( has_last )
				n_esp::push_line( out, last, s, det_col, thickness );
			last     = s;
			has_last = true;
		}
	}

	/* ---- live grenades ---- */
	struct record_t {
		e_kind kind              = kind_none;
		C_BaseHandle thrower{ }; // handle: the pawn can leave mid flight
		Vector3D start{ };       // m_vInitialPosition: tells a new grenade at a reused address apart
		sim_t sim{ };
		std::size_t index        = 0; // sim tick nearest the entity
		bool seen                = false;
	};
	std::unordered_map< C_BaseEntity*, record_t > g_records;

	/* botox csgo team_scale: 0 = this grenade can't hurt us */
	float team_scale( C_BaseEntity* thrower, C_CSPlayerPawn* local, const bool fire )
	{
		if ( !thrower || !is_player_pawn( thrower ) )
			return 1.f;
		if ( thrower == local )
			return fire ? 1.f : cvar_float( "ff_damage_reduction_grenade_self", 1.f );
		if ( thrower->GetTeamNum( ) != local->GetTeamNum( ) || cvar_float( "mp_teammates_are_enemies", 0.f ) != 0.f )
			return 1.f;
		if ( cvar_float( "mp_friendlyfire", 0.f ) == 0.f )
			return 0.f;
		return fire ? cvar_float( "ff_damage_reduction_other", 0.4f ) : cvar_float( "ff_damage_reduction_grenade", 0.85f );
	}

	/* botox csgo in_smoke: a molotov landing in a smoke goes out */
	bool in_smoke( const Vector3D& fire, const std::vector< Cache::Entities >& entities )
	{
		for ( const auto& entry : entities ) {
			if ( !entry.pBaseEntity || std::strcmp( entry.ClassName, "C_SmokeGrenadeProjectile" ) != 0 || !entry.pBaseEntity->GetSceneNode( ) ||
			     !read_field< bool >( entry.pBaseEntity, "C_SmokeGrenadeProjectile", "m_bDidSmokeEffect" ) )
				continue;
			const Vector3D smoke = entry.pBaseEntity->GetSceneNode( )->GetAbsOrigin( );
			const float height   = fire.z - smoke.z;
			if ( ( fire - smoke ).Length( ) <= 166.f && height >= -64.f && height <= 120.f )
				return true;
		}
		return false;
	}

	ImU32 hsv_lerp_red( const float t, const int alpha )
	{
		const float v = 50.f / 255.f + ( 1.f - 50.f / 255.f ) * t;
		const float g = v * ( 1.f - t );
		return IM_COL32( static_cast< int >( v * 255.f + 0.5f ), static_cast< int >( g * 255.f + 0.5f ), static_cast< int >( g * 255.f + 0.5f ), alpha );
	}

	bool line_clear( const Vector3D& from, const Vector3D& to, C_BaseEntity* skip )
	{
		return !trace( from, to, skip, false, MASK_SHOT_BRUSHONLY ).hit;
	}

	/* he damage at the local player ( botox csgo damage(): 99 * exp( -d^2 / 27222 ), x0.6 armour ).
	   ponytail: exposure = 3 line samples ( eye / chest / feet ) instead of csgo's nudged multi-sample, add theirs if numbers read low */
	float he_damage( const Vector3D& explosion, C_CSPlayerPawn* local, C_BaseEntity* thrower )
	{
		const Vector3D origin = local->GetSceneNode( ) ? local->GetSceneNode( )->GetAbsOrigin( ) : Vector3D( );
		const Vector3D eye    = local->GetEyePosition( );
		const Vector3D from   = explosion + Vector3D( 0.f, 0.f, 1.f );
		const Vector3D samples[ 3 ] = { eye, origin + Vector3D( 0.f, 0.f, 36.f ), origin + Vector3D( 0.f, 0.f, 4.f ) };
		int clear = 0;
		for ( const Vector3D& s : samples )
			clear += line_clear( from, s, local ) ? 1 : 0;
		if ( !clear )
			return 0.f;
		const float d = ( eye - explosion ).Length( );
		float dmg     = std::exp( -d * d / 27222.2207f ) * 99.f * ( static_cast< float >( clear ) / 3.f );
		if ( local->GetArmor( ) > 0 )
			dmg *= 0.6f;
		return dmg * team_scale( thrower, local, false );
	}

	void draw_warning( std::vector< n_esp::esp_draw_cmd_t >& out, const Vector3D& point, const float distance, const bool he, const float dmg,
	                   const float progress, const int health )
	{
		const ImVec2 c     = w2s_clamped( point );
		const float radius = std::round( 50.f - ( std::clamp( distance, 36.f, 200.f ) - 36.f ) * 20.f / 164.f );

		n_esp::esp_draw_cmd_t bg;
		bg.type   = n_esp::e_cmd_type::circle_filled;
		bg.p1     = c;
		bg.radius = radius;
		bg.col1   = IM_COL32( 0, 0, 0, 210 );
		out.push_back( bg );

		/* damage fill: csgo radial gradient ( colour centre -> clear rim ) as stacked discs */
		if ( dmg > 0.f && health > 0 ) {
			const float fraction = std::clamp( dmg / static_cast< float >( ( std::min )( 50, health ) ), 0.f, 1.f );
			const ImU32 inner    = hsv_lerp_red( std::sqrt( fraction ), fraction >= 1.f ? 190 : 255 );
			constexpr int k_layers = 8;
			const ImU32 layer_a    = ( ( inner >> IM_COL32_A_SHIFT ) & 0xFF ) / 4;
			for ( int i = 0; i < k_layers; ++i ) {
				n_esp::esp_draw_cmd_t d;
				d.type   = n_esp::e_cmd_type::circle_filled;
				d.p1     = c;
				d.radius = ( radius - 4.f ) * ( 1.f - static_cast< float >( i ) / k_layers );
				d.col1   = ( inner & ~IM_COL32_A_MASK ) | ( layer_a << IM_COL32_A_SHIFT );
				out.push_back( d );
			}
		}

		if ( progress >= 0.f && progress < 1.f ) {
			constexpr int k_segments = 62;
			const int n              = ( std::max )( 1, static_cast< int >( k_segments * ( 1.f - progress ) ) );
			const float sweep        = ( 1.f - progress ) * 6.2831853f;
			ImVec2 prev( c.x + radius - 1.f, c.y );
			for ( int i = 1; i <= n; ++i ) {
				const float a = sweep * static_cast< float >( i ) / n;
				const ImVec2 p( c.x + std::cos( a ) * ( radius - 1.f ), c.y + std::sin( a ) * ( radius - 1.f ) );
				n_esp::push_line( out, prev, p, GET_VARIABLE( g_variables.m_grenade_warning_color, c_color ).get_u32( ), 2.f );
				prev = p;
			}
		}

		const char* const icon = reinterpret_cast< const char* >( he ? u8"\uE02C" : u8"\uE02E" );
		const ImVec2 isize     = n_esp::measure_text( n_esp::esp_font_icon, icon );
		n_esp::push_text( out, n_esp::esp_font_icon, ImVec2( std::floor( c.x - isize.x * 0.5f ), std::floor( c.y - 10.f - isize.y * 0.5f ) ), icon,
		                  IM_COL32( 255, 255, 255, 200 ), 0, 0 );

		char number[ 16 ]{ };
		std::snprintf( number, sizeof( number ), "%d", he ? static_cast< int >( dmg ) : static_cast< int >( std::round( distance / 12.f ) ) );
		const ImVec2 tsize = n_esp::measure_text( n_esp::esp_font_bold, number );
		n_esp::push_text( out, n_esp::esp_font_bold, ImVec2( std::floor( c.x - tsize.x * 0.5f ), std::floor( c.y + isize.y * 0.5f - tsize.y * 0.5f ) ), number,
		                  IM_COL32( 255, 255, 255, 200 ), 0, 0 );
	}

	/* nearest sim tick to where the entity is now, searched forward from the last one ( paths can cross themselves ) */
	std::size_t advance_index( const record_t& r, const Vector3D& pos )
	{
		std::size_t best = r.index;
		float best_d     = ( r.sim.points[ best ] - pos ).Length( );
		const std::size_t last = ( std::min )( r.sim.points.size( ) - 1, r.index + 32 );
		for ( std::size_t i = r.index + 1; i <= last; ++i ) {
			const float d = ( r.sim.points[ i ] - pos ).Length( );
			if ( d < best_d ) {
				best_d = d;
				best   = i;
			}
		}
		return best;
	}

	void update_live( C_CSPlayerPawn* local, const std::vector< Cache::Entities >& entities, std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		const bool paths   = GET_VARIABLE( g_variables.m_grenade_trajectories, bool );
		const bool warning = GET_VARIABLE( g_variables.m_grenade_warning, bool ) && local->GetHealth( ) > 0;
		const bool indicators = GET_VARIABLE( g_variables.m_grenade_indicators, bool );
		const Vector3D local_origin = local->GetSceneNode( ) ? local->GetSceneNode( )->GetAbsOrigin( ) : Vector3D( );
		const std::uint32_t path_col = GET_VARIABLE( g_variables.m_grenade_trajectories_color, c_color ).get_u32( );

		for ( auto& [ entity, record ] : g_records )
			record.seen = false;

		for ( const auto& entry : entities ) {
			C_BaseEntity* const entity = entry.pBaseEntity;
			const char* const cls      = entry.ClassName;
			const bool inferno         = warning && !std::strcmp( cls, "C_Inferno" );
			if ( !entity || ( !inferno && kind_of_projectile( cls ) == kind_none ) || !entity->GetSceneNode( ) )
				continue;

			/* burning molotov: warn by the nearest burning cell */
			if ( inferno ) {
				const C_BaseHandle owner_handle = read_field< C_BaseHandle >( entity, "C_BaseEntity", "m_hOwnerEntity" );
				C_BaseEntity* const owner       = owner_handle.IsValid( ) ? EntitySystem::GetEntityByHandle( owner_handle ) : nullptr;
				if ( team_scale( owner, local, true ) == 0.f )
					continue;
				const std::uint32_t pos_off  = SchemaManager::GetOffset( "C_Inferno", "m_firePositions" );
				const std::uint32_t burn_off = SchemaManager::GetOffset( "C_Inferno", "m_bFireIsBurning" );
				if ( !pos_off || !burn_off )
					continue;
				const int count = std::clamp( read_field< int >( entity, "C_Inferno", "m_fireCount" ), 0, 64 );
				const auto base = reinterpret_cast< std::uintptr_t >( entity );
				float distance  = FLT_MAX;
				Vector3D nearest{ };
				for ( int i = 0; i < count; ++i ) {
					if ( !*reinterpret_cast< const bool* >( base + burn_off + i ) )
						continue;
					const Vector3D cell = *reinterpret_cast< const Vector3D* >( base + pos_off + i * sizeof( Vector3D ) );
					const float d       = ( cell - local_origin ).Length( );
					if ( d < distance ) {
						distance = d;
						nearest  = cell;
					}
				}
				if ( distance > k_warning_range )
					continue;
				const int begin      = read_field< int >( entity, "C_Inferno", "m_nFireEffectTickBegin" );
				const float lifetime = read_field< float >( entity, "C_Inferno", "m_nFireLifetime", 7.f );
				const float progress = begin > 0 && lifetime > 0.f ? std::clamp( ( GlobalVars::GetTickCount( ) - begin ) * k_tick / lifetime, 0.f, 1.f ) : -1.f;
				draw_warning( out, nearest, distance, false, 0.f, progress, local->GetHealth( ) );
				continue;
			}

			const e_kind kind = kind_of_projectile( cls );
			if ( kind != kind_he && kind != kind_molotov )
				continue;
			if ( detonated( entity, kind ) ) {
				g_records.erase( entity );
				continue;
			}

			const Vector3D start = read_field< Vector3D >( entity, "C_BaseCSGrenadeProjectile", "m_vInitialPosition" );
			auto it              = g_records.find( entity );
			if ( it != g_records.end( ) && ( it->second.kind != kind || ( it->second.start - start ).Length( ) > 1.f ) )
				it = ( g_records.erase( it ), g_records.end( ) );
			if ( it == g_records.end( ) ) {
				const Vector3D vel = read_field< Vector3D >( entity, "C_BaseCSGrenadeProjectile", "m_vInitialVelocity" );
				if ( dot( vel, vel ) < 1.f )
					continue; // not networked yet
				record_t r;
				r.kind    = kind;
				r.start   = start;
				r.thrower = read_field< C_BaseHandle >( entity, "C_BaseGrenade", "m_hThrower" );
				simulate( params_for( kind ), start, vel, r.thrower.IsValid( ) ? EntitySystem::GetEntityByHandle( r.thrower ) : nullptr, r.sim );
				if ( !r.sim.valid )
					continue;
				it = g_records.emplace( entity, std::move( r ) ).first;
			}

			record_t& r = it->second;
			r.seen      = true;
			const Vector3D now_pos = entity->GetSceneNode( )->GetAbsOrigin( );
			r.index     = advance_index( r, now_pos );

			/* velocity landing indicators: every thrower, timer = flight left */
			if ( indicators && r.sim.end_tick > 0 && r.index < static_cast< std::size_t >( r.sim.end_tick ) ) {
				const bool fire = kind == kind_molotov;
				if ( fire ? GET_VARIABLE( g_variables.m_grenade_indicator_molotov, bool ) : GET_VARIABLE( g_variables.m_grenade_indicator_he, bool ) ) {
					n_vp_grenade::indicator_style_t style;
					if ( fire ) {
						style.arc           = GET_VARIABLE( g_variables.m_grenade_indicator_molotov_arc_color, c_color ).get_u32( );
						style.icon          = GET_VARIABLE( g_variables.m_grenade_indicator_molotov_icon_color, c_color ).get_u32( );
						style.background    = GET_VARIABLE( g_variables.m_grenade_indicator_molotov_background_color, c_color ).get_u32( );
						style.glow          = GET_VARIABLE( g_variables.m_grenade_indicator_molotov_glow, bool );
						style.glow_strength = GET_VARIABLE( g_variables.m_grenade_indicator_molotov_glow_strength, float );
					} else {
						style.arc           = GET_VARIABLE( g_variables.m_grenade_indicator_he_arc_color, c_color ).get_u32( );
						style.icon          = GET_VARIABLE( g_variables.m_grenade_indicator_he_icon_color, c_color ).get_u32( );
						style.background    = GET_VARIABLE( g_variables.m_grenade_indicator_he_background_color, c_color ).get_u32( );
						style.glow          = GET_VARIABLE( g_variables.m_grenade_indicator_he_glow, bool );
						style.glow_strength = GET_VARIABLE( g_variables.m_grenade_indicator_he_glow_strength, float );
					}
					const float frac = std::clamp( 1.f - static_cast< float >( r.index ) / static_cast< float >( r.sim.end_tick ), 0.f, 1.f );
					n_vp_grenade::push_landing_indicator( out, r.sim.end, frac, fire, style );
				}
			}

			const bool suppressed = kind == kind_molotov && in_smoke( r.sim.end, entities );
			if ( suppressed )
				continue;

			if ( paths ) {
				const bool hits_enemy = kind == kind_he && best_enemy_damage( r.sim.end, local ) > 0;
				const std::uint32_t col =
					hits_enemy ? GET_VARIABLE( g_variables.m_grenade_trajectories_hit_color, c_color ).get_u32( ) : path_col;
				if ( GET_VARIABLE( g_variables.m_grenade_path_glow, bool ) )
					push_glow( out, now_pos, r.sim.points, r.index + 1, col, 2.f, std::clamp( GET_VARIABLE( g_variables.m_grenade_path_glow_strength, float ), 0.f, 1.f ) );
				push_polyline( out, now_pos, r.sim.points, r.index + 1, col, 2.f );
			}

			if ( !warning )
				continue;
			const bool he               = kind == kind_he;
			C_BaseEntity* const thrower = r.thrower.IsValid( ) ? EntitySystem::GetEntityByHandle( r.thrower ) : nullptr;
			if ( team_scale( thrower, local, !he ) == 0.f )
				continue;
			const float distance = ( r.sim.end - local_origin ).Length( );
			if ( distance > k_warning_range )
				continue;
			const float progress = r.sim.end_tick > 0 ? std::clamp( static_cast< float >( r.index ) / r.sim.end_tick, 0.f, 1.f ) : -1.f;
			draw_warning( out, r.sim.end, distance, he, he ? he_damage( r.sim.end, local, thrower ) : 0.f, progress, local->GetHealth( ) );
		}

		std::erase_if( g_records, [ ]( const auto& kv ) { return !kv.second.seen; } );
	}
}

void n_esp::collect_grenades( std::vector< esp_draw_cmd_t >& out )
{
	const bool path = GET_VARIABLE( g_variables.m_grenade_path, bool );
	const bool live = GET_VARIABLE( g_variables.m_grenade_trajectories, bool ) || GET_VARIABLE( g_variables.m_grenade_warning, bool ) ||
	                  GET_VARIABLE( g_variables.m_grenade_indicators, bool );
	C_CSPlayerPawn* const local = C_CSPlayerPawn::GetLocalPlayer( );
	if ( local )
		n_vp_grenade::collect( out );
	else
		n_vp_grenade::reset( );
	if ( !local || ( !path && !live ) ) {
		g_held = { };
		g_records.clear( );
		return;
	}

	if ( path && local->GetHealth( ) > 0 )
		draw_held_path( local, out );
	else
		g_held = { };

	if ( live )
		update_live( local, Cache::GetEntitiesFromCache( ), out );
	else
		g_records.clear( );
}

void n_esp::reset_grenades( )
{
	g_held       = { };
	g_last_throw = -1.f;
	g_records.clear( );
	n_vp_grenade::reset( );
}
