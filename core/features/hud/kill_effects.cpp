#include "hud.h"
#include "mc_xp_orb.h"
#include "vp_impacts.h"
#include "../screen/fx.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <unordered_map>

/* smoke / soul / bouncy balls / minecraft: own particles, game thread only ( spawned from on_event, stepped + projected in on_paint ).
   only victims of the local player, at the death spot */
namespace
{
	struct kfx_particle_t {
		Vector3D m_pos{ }, m_vel{ };
		c_color m_color{ };
		float m_age = 0.f, m_life = 1.f;
		float m_size  = 1.f;
		float m_seed  = 0.f;
		int m_style   = 0;
		bool m_resting = false;
		float m_floor  = 0.f;
		// minecraft: ticks at 20 hz, m_vel = u / tick
		Vector3D m_prev{ };
		float m_tick_acc = 0.f;
		float m_tint[ 3 ]{ };
		int m_tick = 0, m_lifetime = 0, m_icon = 0;
		// model colors: pixel probe id, -1 = colour final
		int m_probe = -1;
	};

	constexpr std::size_t k_kfx_cap = 4096;
	constexpr float k_ball_gravity  = 640.f;
	constexpr int k_smoke_style     = 4;
	constexpr int k_mc_style        = 5;
	constexpr int k_mc_xp_style     = 6;
	constexpr int k_explode_style   = 7;
	constexpr float k_explode_speed[ 2 ]  = { 140.f, 300.f };
	constexpr float k_explode_settle[ 2 ] = { 0.25f, 0.6f };
	constexpr float k_explode_drag        = 6.f;
	constexpr float k_explode_fall_drag   = 1.2f;
	constexpr float k_explode_gravity     = 420.f;

	std::vector< kfx_particle_t > g_kfx{ };
	std::mt19937 g_kfx_rng{ 0x6b667821u };
	double g_kfx_last_real = -1.0;

	float rand01( )
	{
		return std::uniform_real_distribution< float >( 0.f, 1.f )( g_kfx_rng );
	}

	float rand_range( const float lo, const float hi )
	{
		return lo + ( hi - lo ) * rand01( );
	}

	float dot( const Vector3D& a, const Vector3D& b )
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	c_color particle_color( )
	{
		const c_color& picked = GET_VARIABLE( g_variables.m_death_particles_color, c_color );
		if ( GET_VARIABLE( g_variables.m_death_particles_multicolor, bool ) )
			return c_color::from_hsb( rand01( ), 0.75f, 1.f, picked[ 3 ] / 255.f );

		return picked;
	}

	/* model colors ( csgo want_body_color ): the victim's on screen pixel under a body point, read back on the render thread */
	struct probe_request_t {
		int m_x = 0, m_y = 0, m_id = 0;
	};

	std::mutex g_probe_lock;
	std::vector< probe_request_t > g_probe_pending{ };
	std::unordered_map< int, ImU32 > g_probe_done{ };
	int g_probe_next = 0;
	ID3D11Texture2D* g_probe_staging = nullptr;
	DXGI_FORMAT g_probe_format       = DXGI_FORMAT_UNKNOWN;
	constexpr UINT k_probe_max       = 64;

	bool model_colors( ) { return GET_VARIABLE( g_variables.m_death_particles_model_colors, bool ); }

	/* unmirrored projection: the probe reads the frame before f_view's flip pass */
	int request_probe( const Vector3D& at )
	{
		Vector2D screen{ };
		if ( !Math::WorldToScreen( at, screen ) || screen.x < 0.f || screen.y < 0.f || screen.x >= g_ctx.m_width || screen.y >= g_ctx.m_height )
			return -1;
		std::lock_guard lock( g_probe_lock );
		if ( g_probe_pending.size( ) >= k_probe_max * 4 )
			return -1;
		const int id = g_probe_next++ & 0x7fffffff;
		g_probe_pending.push_back( { static_cast< int >( screen.x ), static_cast< int >( screen.y ), id } );
		return id;
	}

	void push( const kfx_particle_t& particle )
	{
		if ( g_kfx.size( ) < k_kfx_cap )
			g_kfx.push_back( particle );
	}

	Vector3D abs_origin( C_BaseEntity* entity )
	{
		CGameSceneNode* node = entity->GetSceneNode( );
		return node ? node->GetAbsOrigin( ) : Vector3D( );
	}

	/* csgo 19 hitbox centres -> cs2 skeleton bones ( valve/functions/bone_system.h ), jiggle bone skipped */
	void body_points( C_BaseEntity* victim, std::vector< Vector3D >& points )
	{
		static constexpr int k_bones[ ] = { BONE_HEAD_0,      BONE_NECK_0,      BONE_PELVIS,      BONE_SPINE_0,     BONE_SPINE_1,     BONE_SPINE_2,
			                                BONE_SPINE_3,     BONE_LEG_UPPER_L, BONE_LEG_UPPER_R, BONE_LEG_LOWER_L, BONE_LEG_LOWER_R, BONE_ANKLE_L,
			                                BONE_ANKLE_R,     BONE_HAND_L,      BONE_HAND_R,      BONE_ARM_UPPER_L, BONE_ARM_LOWER_L, BONE_ARM_UPPER_R,
			                                BONE_ARM_LOWER_R };
		points.reserve( std::size( k_bones ) );
		for ( const int bone : k_bones ) {
			Vector3D point{ };
			if ( n_hud::bone_position( victim, bone, point ) )
				points.push_back( point );
		}
	}

	void spawn_soul( C_BaseEntity* victim )
	{
		const int style  = std::clamp( GET_VARIABLE( g_variables.m_death_particles_soul_style, int ), 0, 4 );
		const int amount = std::clamp( GET_VARIABLE( g_variables.m_death_particles_amount, int ), 1, 40 );
		const float size = std::clamp( GET_VARIABLE( g_variables.m_death_particles_size, float ), 0.25f, 4.f );
		const float life = std::clamp( GET_VARIABLE( g_variables.m_death_particles_lifetime, float ), 0.5f, 10.f );

		std::vector< Vector3D > points{ };
		body_points( victim, points );

		const Vector3D origin = abs_origin( victim );
		const bool body       = model_colors( ) && !points.empty( );
		if ( points.empty( ) )
			for ( int i = 0; i < 8; i++ )
				points.push_back( origin + Vector3D( 0.f, 0.f, 8.f + 8.f * static_cast< float >( i ) ) );

		const Vector3D core = points.front( ) + Vector3D( 0.f, 0.f, 40.f );
		const float feet    = origin.z;

		for ( const Vector3D& point : points ) {
			const int probe = body ? request_probe( point ) : -1;
			for ( int i = 0; i < amount; i++ ) {
				if ( g_kfx.size( ) >= k_kfx_cap )
					return;
				kfx_particle_t particle{ };
				particle.m_pos   = point + Vector3D( rand_range( -5.f, 5.f ), rand_range( -5.f, 5.f ), rand_range( -5.f, 5.f ) );
				particle.m_style = style == 4 ? k_explode_style : style;

				const float angle = rand_range( 0.f, 6.2831853f );

				switch ( style ) {
				case 0: {
					const float speed = rand_range( 8.f, 30.f );
					particle.m_vel    = Vector3D( std::cos( angle ) * speed, std::sin( angle ) * speed, rand_range( 4.f, 15.f ) );
					break;
				}
				case 1: particle.m_vel = Vector3D( rand_range( -2.5f, 2.5f ), rand_range( -2.5f, 2.5f ), rand_range( 12.f, 45.f ) ); break;
				case 2: {
					const float speed = rand_range( 15.f, 50.f );
					particle.m_vel    = Vector3D( std::cos( angle ) * speed, std::sin( angle ) * speed, rand_range( -10.f, 10.f ) );
					break;
				}
				case 4: {
					const float z  = rand_range( -0.35f, 1.f ), r = std::sqrt( 1.f - z * z );
					particle.m_vel = Vector3D( std::cos( angle ) * r, std::sin( angle ) * r, z ) * rand_range( k_explode_speed[ 0 ], k_explode_speed[ 1 ] );
					// floor trace point: step_explode xy drag must stay constant + exact, burst ends at v_xy / drag
					const Vector3D settle = particle.m_pos + Vector3D( particle.m_vel.x, particle.m_vel.y, 0.f ) * ( 1.f / k_explode_drag );
					n_hud::trace_hit_t trace{ };
					const bool ok    = n_hud::trace_line( settle, settle - Vector3D( 0.f, 0.f, 4096.f ), MASK_SOLID_BRUSHONLY, trace );
					particle.m_floor = !ok || trace.m_fraction <= 0.f ? feet : trace.m_end.z;
					break;
				}
				default: {
					Vector3D to_core   = core - particle.m_pos;
					const float length = to_core.Length( );
					if ( length > 0.1f )
						to_core = to_core * ( 1.f / length );
					particle.m_vel = to_core * rand_range( 20.f, 40.f );
					break;
				}
				}

				particle.m_size  = rand_range( 1.f, 2.f ) * size;
				particle.m_life  = rand_range( 0.7f, 1.f ) * life;
				particle.m_seed  = rand01( );
				particle.m_color = particle_color( );
				particle.m_probe = probe;
				push( particle );
			}
		}
	}

	void spawn_smoke( C_BaseEntity* victim )
	{
		const int amount = std::clamp( GET_VARIABLE( g_variables.m_death_particles_amount, int ), 1, 40 );
		const float size = std::clamp( GET_VARIABLE( g_variables.m_death_particles_size, float ), 0.25f, 3.f );
		const float life = std::clamp( GET_VARIABLE( g_variables.m_death_particles_lifetime, float ), 0.5f, 10.f );

		const auto random_dir = [ ]( ) {
			const float z = rand_range( -1.f, 1.f ), angle = rand_range( 0.f, 6.2831853f ), r = std::sqrt( 1.f - z * z );
			return Vector3D( std::cos( angle ) * r, std::sin( angle ) * r, z );
		};

		const auto emit = [ & ]( const Vector3D& at, const Vector3D& dir, const float radius ) {
			kfx_particle_t puff{ };
			puff.m_pos   = at;
			puff.m_vel   = dir * rand_range( 2.f, 9.f ) + Vector3D( 0.f, 0.f, rand_range( 2.f, 8.f ) );
			puff.m_style = k_smoke_style;
			puff.m_size  = radius * rand_range( 0.75f, 1.15f ) * size;
			puff.m_life  = rand_range( 0.6f, 1.f ) * life;
			puff.m_seed  = rand01( );
			const int shade = static_cast< int >( rand_range( 150.f, 205.f ) );
			puff.m_color    = c_color( shade, shade, shade, 255 );
			push( puff );
		};

		/* csgo: each hitbox capsule a..b, radius. cs2: consecutive skeleton bones as the capsule ends, 4u radius */
		static constexpr int k_segments[ ][ 2 ] = { { BONE_PELVIS, BONE_SPINE_1 },        { BONE_SPINE_1, BONE_SPINE_3 },        { BONE_SPINE_3, BONE_NECK_0 },
			                                        { BONE_NECK_0, BONE_HEAD_0 },         { BONE_ARM_UPPER_L, BONE_ARM_LOWER_L }, { BONE_ARM_LOWER_L, BONE_HAND_L },
			                                        { BONE_ARM_UPPER_R, BONE_ARM_LOWER_R }, { BONE_ARM_LOWER_R, BONE_HAND_R },    { BONE_LEG_UPPER_L, BONE_LEG_LOWER_L },
			                                        { BONE_LEG_LOWER_L, BONE_ANKLE_L },   { BONE_LEG_UPPER_R, BONE_LEG_LOWER_R }, { BONE_LEG_LOWER_R, BONE_ANKLE_R } };
		bool any_bone = false;
		for ( const auto& segment : k_segments ) {
			Vector3D a{ }, b{ };
			if ( !n_hud::bone_position( victim, segment[ 0 ], a ) || !n_hud::bone_position( victim, segment[ 1 ], b ) )
				continue;
			const float radius = segment[ 1 ] == BONE_HEAD_0 ? 5.f : 4.f;
			any_bone           = true;
			for ( int i = 0; i < amount; i++ ) {
				const Vector3D dir = random_dir( );
				emit( a + ( b - a ) * rand01( ) + dir * ( radius * rand_range( 0.f, 0.6f ) ), dir, radius );
			}
		}

		if ( !any_bone ) {
			const Vector3D origin = abs_origin( victim );
			for ( int i = 0; i < amount * 8; i++ ) {
				const Vector3D dir = random_dir( );
				emit( origin + Vector3D( 0.f, 0.f, rand_range( 6.f, 66.f ) ) + dir * rand_range( 0.f, 6.f ), dir, 6.f );
			}
		}
	}

	void step_smoke( kfx_particle_t& puff, const float dt )
	{
		puff.m_vel = puff.m_vel * ( std::max )( 0.f, 1.f - 2.5f * dt );
		puff.m_vel.z += 6.f * dt;
		puff.m_pos = puff.m_pos + puff.m_vel * dt;
	}

	/* minecraft 1.21.11 crit hit, decompiled: ClientboundAnimatePacket( target, 4 ) -> TrackingEmitter( CRIT, 3 ticks ):
	   per tick 16 tries d e f in unit ball, pos = bb * ( d / 4, 0.5 + e / 4, f / 4 ), vel ( d, e + 0.2, f ) -> CritParticle.
	   1 block = 40u ( 1.8 block player = 72u ), particle m_tick_acc < 0 = emitter tick not reached yet */
	constexpr float k_mc_block = 40.f;

	// textures/particle/critical_hit.png rgb, 0 = clear
	constexpr std::uint32_t k_mc_crit[ 8 ][ 8 ] = {
		{ 0xffffff, 0, 0, 0, 0, 0, 0xffffff, 0 },
		{ 0, 0xffffff, 0xcecece, 0, 0xcecece, 0xffffff, 0, 0 },
		{ 0, 0xcecece, 0xffffff, 0xcecece, 0xffffff, 0xcecece, 0, 0 },
		{ 0, 0, 0xcecece, 0xffffff, 0xcecece, 0, 0, 0 },
		{ 0, 0xcecece, 0xffffff, 0xcecece, 0xffffff, 0xcecece, 0, 0 },
		{ 0, 0xffffff, 0xcecece, 0, 0xcecece, 0xffffff, 0, 0 },
		{ 0xffffff, 0, 0, 0, 0, 0, 0xffffff, 0 },
		{ 0, 0, 0, 0, 0, 0, 0, 0 },
	};

	void mc_tick( kfx_particle_t& crit )
	{
		crit.m_prev = crit.m_pos;
		if ( crit.m_tick++ >= crit.m_lifetime ) {
			crit.m_age = crit.m_life;
			return;
		}
		crit.m_vel.z -= 0.04f * 0.5f * k_mc_block;
		crit.m_pos = crit.m_pos + crit.m_vel;
		crit.m_vel = crit.m_vel * 0.7f;
		crit.m_tint[ 1 ] *= 0.96f;
		crit.m_tint[ 2 ] *= 0.9f;
	}

	/* ExperienceOrb cgz, decompiled: bb 0.5 block, gravity 0.03, drag 0.98, ground 0.6 * 0.98, lands below -0.03 bounce 0.4.
	   player pull / pickup / merge skipped. csgo swept a 20u box, cs2 a line ( hull ray unverified ) */
	void mc_xp_tick( kfx_particle_t& orb )
	{
		orb.m_prev = orb.m_pos;
		orb.m_vel.z -= 0.03f * k_mc_block;
		const float fall = orb.m_vel.z;

		Vector3D move = orb.m_vel;
		bool ground   = false;
		for ( int i = 0; i < 3 && !move.IsZero( ); i++ ) {
			n_hud::trace_hit_t trace{ };
			if ( !n_hud::trace_line( orb.m_pos, orb.m_pos + move, MASK_SOLID_BRUSHONLY, trace ) || trace.m_fraction <= 0.f )
				break;
			orb.m_pos = trace.m_end;
			if ( trace.m_fraction >= 1.f )
				break;

			const Vector3D normal = trace.m_normal;
			ground                = ground || ( normal.z > 0.7f && move.z < 0.f );
			orb.m_vel             = orb.m_vel - normal * dot( orb.m_vel, normal );
			move                  = move * ( 1.f - trace.m_fraction );
			move                  = move - normal * dot( move, normal );
			orb.m_pos             = orb.m_pos + normal * 0.25f;
		}

		orb.m_vel = orb.m_vel * ( ground ? 0.6f * 0.98f : 0.98f );
		if ( ground && fall < -0.03f * k_mc_block )
			orb.m_vel.z = -fall * 0.4f;
	}

	// ExperienceOrb.getExperienceValue split + getIcon
	constexpr int k_mc_xp_steps[] = { 2477, 1237, 617, 307, 149, 73, 37, 17, 7, 3 };

	int mc_xp_value( const int xp )
	{
		for ( const int step : k_mc_xp_steps )
			if ( xp >= step )
				return step;
		return 1;
	}

	int mc_xp_icon( const int value )
	{
		int icon = 10;
		for ( const int step : k_mc_xp_steps ) {
			if ( value >= step )
				return icon;
			icon--;
		}
		return 0;
	}

	void spawn_mc_xp( C_BaseEntity* victim, const float size )
	{
		const float life = std::clamp( GET_VARIABLE( g_variables.m_death_particles_mc_xp_time, float ), 1.f, 60.f );
		const int count  = std::uniform_int_distribution< int >( 4, 10 )( g_kfx_rng );

		for ( int i = 0; i < count; i++ ) {
			kfx_particle_t orb{ };
			orb.m_style = k_mc_xp_style;
			orb.m_life  = life;
			orb.m_pos = orb.m_prev = abs_origin( victim ) + Vector3D( 0.f, 0.f, 1.f );
			orb.m_vel   = Vector3D( ( rand01( ) * 0.2f - 0.1f ) * 2.f, ( rand01( ) * 0.2f - 0.1f ) * 2.f, rand01( ) * 0.2f * 2.f ) * k_mc_block;
			orb.m_size  = size;
			orb.m_icon  = mc_xp_icon( mc_xp_value( std::uniform_int_distribution< int >( 1, 40 )( g_kfx_rng ) ) );
			push( orb );
		}
	}

	void spawn_mc( C_BaseEntity* victim )
	{
		const float size = std::clamp( GET_VARIABLE( g_variables.m_death_particles_size, float ), 0.25f, 3.f );
		const int mode   = std::clamp( GET_VARIABLE( g_variables.m_death_particles_mc_mode, int ), 0, 2 );

		if ( mode != 0 )
			spawn_mc_xp( victim, size );
		if ( mode == 2 )
			return;

		Vector3D mins( -16.f, -16.f, 0.f ), maxs( 16.f, 16.f, 72.f );
		if ( CCollisionProperty* collision = victim->GetCollisionProperty( ) ) {
			mins = collision->GetMins( );
			maxs = collision->GetMaxs( );
		}
		const Vector3D feet = abs_origin( victim );
		const float width   = maxs.x - mins.x;
		const float height  = maxs.z - mins.z;

		for ( int burst = 0; burst < 3; burst++ )
			for ( int i = 0; i < 16; i++ ) {
				const float d = rand_range( -1.f, 1.f ), e = rand_range( -1.f, 1.f ), f = rand_range( -1.f, 1.f );
				if ( d * d + e * e + f * f > 1.f )
					continue;

				kfx_particle_t crit{ };
				crit.m_style    = k_mc_style;
				crit.m_life     = 10.f;
				crit.m_tick_acc = -static_cast< float >( burst );
				crit.m_pos      = feet + Vector3D( width * d / 4.f, width * f / 4.f, mins.z + height * ( 0.5f + e / 4.f ) );

				Vector3D base( rand_range( -1.f, 1.f ), rand_range( -1.f, 1.f ), rand_range( -1.f, 1.f ) );
				const float length = base.Length( );
				base = length > 1e-4f ? base * ( ( rand01( ) + rand01( ) + 1.f ) * 0.15f * 0.4f / length ) : Vector3D( 0.f, 0.f, 0.f );
				base.z += 0.1f;
				crit.m_vel = ( base * 0.1f + Vector3D( d, f, e + 0.2f ) * 0.4f ) * k_mc_block;

				const float shade = rand01( ) * 0.3f + 0.6f;
				crit.m_tint[ 0 ] = crit.m_tint[ 1 ] = crit.m_tint[ 2 ] = shade;
				crit.m_size     = 0.1f * ( rand01( ) * 0.5f + 0.5f ) * 2.f * 0.75f * k_mc_block * size;
				crit.m_lifetime = ( std::max )( static_cast< int >( 6.f / ( rand01( ) * 0.8f + 0.6f ) ), 1 );

				mc_tick( crit ); // CritParticle ctor ticks once
				push( crit );
			}
	}

	void spawn_balls( C_BaseEntity* victim )
	{
		const int amount = std::clamp( GET_VARIABLE( g_variables.m_death_particles_amount, int ), 5, 100 );
		const float size = std::clamp( GET_VARIABLE( g_variables.m_death_particles_size, float ), 0.5f, 4.f );
		const float life = std::clamp( GET_VARIABLE( g_variables.m_death_particles_lifetime, float ), 1.f, 8.f );

		const Vector3D origin = abs_origin( victim ) + Vector3D( 0.f, 0.f, 40.f );

		/* model colors: each ball pops out of a random body part and takes its colour */
		std::vector< Vector3D > points{ };
		std::vector< int > probes{ };
		if ( model_colors( ) ) {
			body_points( victim, points );
			for ( const Vector3D& point : points )
				probes.push_back( request_probe( point ) );
		}

		for ( int i = 0; i < amount; i++ ) {
			kfx_particle_t ball{ };
			if ( points.empty( ) )
				ball.m_pos = origin + Vector3D( rand_range( -8.f, 8.f ), rand_range( -8.f, 8.f ), rand_range( -4.f, 6.f ) );
			else {
				const std::size_t pick = std::uniform_int_distribution< std::size_t >( 0, points.size( ) - 1 )( g_kfx_rng );
				ball.m_pos   = points[ pick ] + Vector3D( rand_range( -1.5f, 1.5f ), rand_range( -1.5f, 1.5f ), rand_range( -1.5f, 1.5f ) );
				ball.m_probe = probes[ pick ];
			}

			const float angle = rand_range( 0.f, 6.2831853f );
			const float speed = rand_range( 80.f, 260.f );
			ball.m_vel        = Vector3D( std::cos( angle ) * speed, std::sin( angle ) * speed, rand_range( 180.f, 420.f ) );
			ball.m_style      = -1;
			ball.m_size       = rand_range( 1.6f, 3.2f ) * size;
			ball.m_life       = rand_range( 0.8f, 1.2f ) * life;
			ball.m_color      = particle_color( );
			push( ball );
		}
	}

	void step_ball( kfx_particle_t& ball, const float dt )
	{
		if ( ball.m_resting )
			return;

		ball.m_vel.z -= k_ball_gravity * dt;

		Vector3D move = ball.m_vel * dt;

		// one trace per 24u of travel, max 4: fast balls don't tunnel through thin brushes
		const int steps   = std::clamp( static_cast< int >( std::ceil( move.Length( ) / 24.f ) ), 1, 4 );
		const float slice = 1.f / static_cast< float >( steps );

		for ( int i = 0; i < steps; i++ ) {
			const Vector3D target = ball.m_pos + move * slice;

			n_hud::trace_hit_t trace{ };
			if ( !n_hud::trace_line( ball.m_pos, target, MASK_SOLID, trace ) || trace.m_fraction <= 0.f ) {
				ball.m_resting = true;
				return;
			}

			if ( trace.m_fraction >= 1.f ) {
				ball.m_pos = target;
				continue;
			}

			const Vector3D normal = trace.m_normal;
			ball.m_pos            = trace.m_end + normal * 0.25f;

			const float into   = dot( ball.m_vel, normal );
			const Vector3D tan = ball.m_vel - normal * into;
			ball.m_vel         = tan * 0.85f - normal * ( into * 0.62f );
			move               = ball.m_vel * ( dt * ( 1.f - trace.m_fraction ) );

			if ( normal.z > 0.7f && ball.m_vel.Length( ) < 24.f ) {
				ball.m_vel     = Vector3D( 0.f, 0.f, 0.f );
				ball.m_resting = true;
				return;
			}
		}
	}

	void step_soul( kfx_particle_t& particle, const float dt )
	{
		particle.m_vel.z += ( particle.m_style == 3 ? 6.f : 14.f ) * dt;
		particle.m_vel = particle.m_vel * ( std::max )( 0.f, 1.f - 0.6f * dt );

		if ( particle.m_style == 1 || particle.m_style == 2 ) {
			const float jitter = particle.m_style == 1 ? 1.2f : 0.6f;
			particle.m_pos.x += rand_range( -jitter, jitter );
			particle.m_pos.y += rand_range( -jitter, jitter );
		}

		particle.m_pos = particle.m_pos + particle.m_vel * dt;
	}

	void step_explode( kfx_particle_t& particle, const float dt )
	{
		const float s   = std::clamp( ( particle.m_age - k_explode_settle[ 0 ] ) / ( k_explode_settle[ 1 ] - k_explode_settle[ 0 ] ), 0.f, 1.f );
		const float ramp = s * s * ( 3.f - 2.f * s );

		const auto integrate = [ dt ]( float& pos, float& vel, const float drag, const float gravity ) {
			const float decay = std::exp( -drag * dt ), terminal = gravity / drag;
			pos += ( vel + terminal ) * ( 1.f - decay ) / drag - terminal * dt;
			vel = ( vel + terminal ) * decay - terminal;
		};
		integrate( particle.m_pos.x, particle.m_vel.x, k_explode_drag, 0.f );
		integrate( particle.m_pos.y, particle.m_vel.y, k_explode_drag, 0.f );
		integrate( particle.m_pos.z, particle.m_vel.z, k_explode_drag + ( k_explode_fall_drag - k_explode_drag ) * ramp, k_explode_gravity * ramp );

		const float rest = particle.m_floor + particle.m_size;
		if ( particle.m_pos.z <= rest ) {
			particle.m_pos.z = rest;
			particle.m_vel.z = ( std::max )( particle.m_vel.z, 0.f );
		}
	}

	/* csgo kfx_quad world billboards ( d3d9 shader ) -> screen prims: corner = centre + ( right * x + up * y ) * radius */
	struct billboard_t {
		Vector3D m_right{ }, m_up{ };
		n_hud::frame_t* m_frame = nullptr;
	};

	enum e_kfx_kind : int { kfx_square, kfx_disc, kfx_glow, kfx_smoke, kfx_shape };

	void kfx_quad( const billboard_t& view, const Vector3D& at, const float radius, const float x0, const float y0, const float x1, const float y1,
	               const e_kfx_kind kind, const ImU32 color, const float spin = 0.f, const int shape = 0 )
	{
		const float cx = ( x0 + x1 ) * 0.5f, cy = ( y0 + y1 ) * 0.5f;
		const Vector3D centre = at + ( view.m_right * cx + view.m_up * cy ) * radius;

		ImVec2 screen{ }, edge{ };
		if ( !n_hud::world_to_screen( centre, screen ) || !n_hud::world_to_screen( centre + view.m_right * radius, edge ) )
			return;

		const float scale = std::hypot( edge.x - screen.x, edge.y - screen.y );
		const float half_w = ( x1 - x0 ) * 0.5f * scale, half_h = ( y1 - y0 ) * 0.5f * scale;
		if ( half_w < 0.05f || half_w > 4096.f )
			return;

		n_hud::prim_t prim{ };
		prim.m_pos   = screen;
		prim.m_color = color;
		prim.m_spin  = spin;
		prim.m_shape = shape;
		switch ( kind ) {
		case kfx_square:
			prim.m_kind = n_hud::prim_t::rect;
			prim.m_pos  = ImVec2( screen.x - half_w, screen.y - half_h );
			prim.m_max  = ImVec2( screen.x + half_w, screen.y + half_h );
			break;
		case kfx_disc:
			prim.m_kind   = n_hud::prim_t::circle;
			prim.m_radius = half_w;
			break;
		case kfx_glow:
			prim.m_kind   = n_hud::prim_t::glow;
			prim.m_radius = half_w;
			break;
		case kfx_smoke:
			prim.m_kind   = n_hud::prim_t::smoke;
			prim.m_radius = half_w;
			break;
		case kfx_shape:
			prim.m_kind   = n_hud::prim_t::shape;
			prim.m_radius = half_w;
			break;
		}
		view.m_frame->m_prims.push_back( prim );
	}

	/* pixel art spanning -1..1, row 0 on top: one square per texel, texel( x, y ) == 0 = clear */
	template < typename T >
	void kfx_sprite( const billboard_t& view, const Vector3D& at, const float radius, const int texels, T&& texel )
	{
		const float step = 2.f / static_cast< float >( texels );
		for ( int y = 0; y < texels; y++ )
			for ( int x = 0; x < texels; x++ )
				if ( const ImU32 color = texel( x, y ) )
					kfx_quad( view, at, radius, -1.f + step * x, 1.f - step * ( y + 1 ), -1.f + step * ( x + 1 ), 1.f - step * y, kfx_square, color );
	}

	void kill_effects_shape( const billboard_t& view, const Vector3D& at, const float size, const int shape, const c_color& color, const c_color* glow,
	                         const float alpha, const float spin )
	{
		if ( !shape ) {
			if ( glow )
				kfx_quad( view, at, size, -2.8f, -2.8f, 2.8f, 2.8f, kfx_glow, glow->get_u32( alpha ) );
			else
				kfx_quad( view, at, size, -1.f, -1.f, 1.f, 1.f, kfx_disc, color.get_u32( alpha ) );
			return;
		}
		// shape over its glow
		if ( glow )
			kfx_quad( view, at, size, -2.8f, -2.8f, 2.8f, 2.8f, kfx_glow, glow->get_u32( alpha * 0.5f ) );
		kfx_quad( view, at, size * n_particle_shape::k_scale, -1.f, -1.f, 1.f, 1.f, kfx_shape, color.get_u32( alpha ), spin, shape );
	}
}

void n_hud::kill_on_death( C_BaseEntity* victim )
{
	if ( !GET_VARIABLE( g_variables.m_death_particles, bool ) || !victim->GetSceneNode( ) )
		return;

	switch ( GET_VARIABLE( g_variables.m_death_particles_type, int ) ) {
	case 3: spawn_smoke( victim ); return;
	case 5: spawn_soul( victim ); return;
	case 6: spawn_balls( victim ); return;
	case 8: spawn_mc( victim ); return;
	case 10: {
		/* Mori + velocity skip teamkills */
		C_CSPlayerPawn* const local = C_CSPlayerPawn::GetLocalPlayer( );
		if ( local && victim->GetTeamNum( ) != local->GetTeamNum( ) )
			n_vp_impacts::death_effect( victim, GET_VARIABLE( g_variables.m_death_particles_color, c_color ) );
		return;
	}
	default: return;
	}
}

void n_hud::kill_level_change( )
{
	g_kfx.clear( );
	g_kfx_last_real = -1.0;
	std::lock_guard lock( g_probe_lock );
	g_probe_pending.clear( );
	g_probe_done.clear( );
}

/* render thread, before the flip / res spoof passes: up to 64 requested pixels copied into a staging row and read back */
void n_hud::kill_probe_render( )
{
	std::vector< probe_request_t > requests;
	{
		std::lock_guard lock( g_probe_lock );
		if ( g_probe_pending.empty( ) )
			return;
		const std::size_t take = std::min< std::size_t >( g_probe_pending.size( ), k_probe_max );
		requests.assign( g_probe_pending.begin( ), g_probe_pending.begin( ) + take );
		g_probe_pending.erase( g_probe_pending.begin( ), g_probe_pending.begin( ) + take );
	}

	std::unordered_map< int, ImU32 > results;
	{
		std::lock_guard lock( n_fx::g_lock );
		n_fx::frame_t frame{ };
		if ( n_fx::g_dead || !n_fx::acquire( ) || !n_fx::begin_frame( frame ) )
			return;

		D3D11_TEXTURE2D_DESC desc{ };
		frame.m_back->GetDesc( &desc );
		if ( g_probe_staging && g_probe_format != desc.Format ) {
			g_probe_staging->Release( );
			g_probe_staging = nullptr;
		}
		if ( !g_probe_staging ) {
			D3D11_TEXTURE2D_DESC staging{ };
			staging.Width            = k_probe_max;
			staging.Height           = 1;
			staging.MipLevels        = 1;
			staging.ArraySize        = 1;
			staging.Format           = desc.Format;
			staging.SampleDesc.Count = 1;
			staging.Usage            = D3D11_USAGE_STAGING;
			staging.CPUAccessFlags   = D3D11_CPU_ACCESS_READ;
			if ( FAILED( frame.m_device->CreateTexture2D( &staging, nullptr, &g_probe_staging ) ) )
				g_probe_staging = nullptr;
			g_probe_format = desc.Format;
			MESSAGE_INFO( "[f_hud] model colors: probe staging format %d %s", static_cast< int >( desc.Format ), g_probe_staging ? "ok" : "FAILED" );
		}

		if ( g_probe_staging ) {
			for ( std::size_t i = 0; i < requests.size( ); ++i ) {
				const UINT x = static_cast< UINT >( std::clamp( requests[ i ].m_x, 0, static_cast< int >( desc.Width ) - 1 ) );
				const UINT y = static_cast< UINT >( std::clamp( requests[ i ].m_y, 0, static_cast< int >( desc.Height ) - 1 ) );
				const D3D11_BOX box{ x, y, 0, x + 1, y + 1, 1 };
				frame.m_context->CopySubresourceRegion( g_probe_staging, 0, static_cast< UINT >( i ), 0, 0, frame.m_back, 0, &box );
			}

			D3D11_MAPPED_SUBRESOURCE mapped{ };
			if ( SUCCEEDED( frame.m_context->Map( g_probe_staging, 0, D3D11_MAP_READ, 0, &mapped ) ) ) {
				const auto* const texels = static_cast< const std::uint32_t* >( mapped.pData );
				for ( std::size_t i = 0; i < requests.size( ); ++i ) {
					const std::uint32_t t = texels[ i ];
					ImU32 rgb             = 0;
					switch ( desc.Format ) {
					case DXGI_FORMAT_R8G8B8A8_UNORM:
					case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: rgb = t & 0xffffff; break;
					case DXGI_FORMAT_B8G8R8A8_UNORM:
					case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: rgb = ( ( t >> 16 ) & 0xff ) | ( t & 0xff00 ) | ( ( t & 0xff ) << 16 ); break;
					case DXGI_FORMAT_R10G10B10A2_UNORM:
						rgb = ( ( t >> 2 ) & 0xff ) | ( ( ( t >> 12 ) & 0xff ) << 8 ) | ( ( ( t >> 22 ) & 0xff ) << 16 );
						break;
					default: continue;
					}
					results[ requests[ i ].m_id ] = rgb;
				}
				frame.m_context->Unmap( g_probe_staging, 0 );
			}
		}
		n_fx::end_frame( frame );
	}

	std::lock_guard lock( g_probe_lock );
	if ( g_probe_done.size( ) > 4096 )
		g_probe_done.clear( );
	for ( const auto& [ id, rgb ] : results )
		g_probe_done[ id ] = rgb;
}

void n_hud::kill_probe_release( )
{
	std::lock_guard lock( n_fx::g_lock );
	if ( g_probe_staging )
		g_probe_staging->Release( );
	g_probe_staging = nullptr;
}

void n_hud::kill_paint( frame_t& frame )
{
	const double now = now_seconds( );

	if ( !frame.m_game.m_in_game || !GET_VARIABLE( g_variables.m_death_particles, bool ) )
		g_kfx.clear( );

	const float dt  = g_kfx_last_real < 0.0 ? 0.f : std::clamp( static_cast< float >( now - g_kfx_last_real ), 0.f, 0.05f );
	g_kfx_last_real = now;

	if ( g_kfx.empty( ) )
		return;

	{
		std::lock_guard lock( g_probe_lock );
		for ( kfx_particle_t& particle : g_kfx ) {
			if ( particle.m_probe < 0 )
				continue;
			const auto found = g_probe_done.find( particle.m_probe );
			if ( found == g_probe_done.end( ) )
				continue;
			const ImU32 rgb  = found->second;
			particle.m_color = c_color( static_cast< int >( rgb & 0xff ), static_cast< int >( ( rgb >> 8 ) & 0xff ), static_cast< int >( ( rgb >> 16 ) & 0xff ),
			                            static_cast< int >( particle.m_color[ 3 ] ) );
			particle.m_probe = -1;
		}
	}

	billboard_t view{ };
	Vector3D eye{ };
	view_vectors( view.m_right, view.m_up, eye );
	view.m_frame = &frame;

	const bool glow  = GET_VARIABLE( g_variables.m_death_particles_glow, bool );
	const int shape  = std::clamp( GET_VARIABLE( g_variables.m_death_particles_soul_shape, int ), 0, n_particle_shape::k_last );

	/* no depth test on screen: far first */
	std::sort( g_kfx.begin( ), g_kfx.end( ), [ & ]( const kfx_particle_t& a, const kfx_particle_t& b ) {
		const Vector3D da = a.m_pos - eye, db = b.m_pos - eye;
		return dot( da, da ) > dot( db, db );
	} );

	for ( kfx_particle_t& particle : g_kfx ) {
		particle.m_age += dt;
		if ( particle.m_age >= particle.m_life )
			continue;

		if ( particle.m_style == k_mc_style ) {
			for ( particle.m_tick_acc += dt * 20.f; particle.m_tick_acc >= 1.f && particle.m_age < particle.m_life; particle.m_tick_acc -= 1.f )
				mc_tick( particle );
			const Vector3D at = particle.m_prev + ( particle.m_pos - particle.m_prev ) * particle.m_tick_acc;
			if ( particle.m_tick_acc >= 0.f && particle.m_age < particle.m_life ) {
				const auto channel = [ & ]( const int i ) { return static_cast< ImU32 >( std::clamp( particle.m_tint[ i ], 0.f, 1.f ) * 255.f ); };
				kfx_sprite( view, at, particle.m_size, 8, [ & ]( const int x, const int y ) -> ImU32 {
					const std::uint32_t rgb = k_mc_crit[ y ][ x ];
					if ( !rgb )
						return 0u;
					const auto mix = [ & ]( const int shift, const int i ) { return ( ( rgb >> shift ) & 0xff ) * channel( i ) / 255u; };
					return IM_COL32( mix( 16, 0 ), mix( 8, 1 ), mix( 0, 2 ), 255 );
				} );
			}
			continue;
		}

		if ( particle.m_style == k_mc_xp_style ) {
			for ( particle.m_tick_acc += dt * 20.f; particle.m_tick_acc >= 1.f; particle.m_tick_acc -= 1.f )
				mc_xp_tick( particle );
			// ExperienceOrbRenderer: quad 0.3 block, raised 0.1 + 0.075, tint pulses with age, vertex alpha 128
			const float scale = particle.m_size * 0.3f * k_mc_block;
			const Vector3D at = particle.m_prev + ( particle.m_pos - particle.m_prev ) * particle.m_tick_acc +
			                    Vector3D( 0.f, 0.f, 0.1f * k_mc_block + scale * 0.25f );
			const float phase = particle.m_age * 20.f / 2.f;
			const auto red    = static_cast< ImU32 >( ( std::sin( phase ) + 1.f ) * 0.5f * 255.f );
			const auto blue   = static_cast< ImU32 >( ( std::sin( phase + 4.18879f ) + 1.f ) * 0.1f * 255.f );
			const float fade  = std::clamp( ( particle.m_life - particle.m_age ) / ( std::min )( 1.5f, particle.m_life * 0.5f ), 0.f, 1.f );
			const auto alpha  = static_cast< ImU32 >( fade * fade * ( 3.f - 2.f * fade ) * 128.f );
			if ( alpha )
				kfx_sprite( view, at, scale * 0.5f, 16, [ & ]( const int x, const int y ) -> ImU32 {
					const char key = k_mc_xp_orb[ particle.m_icon ][ y ][ x ];
					if ( key == '.' )
						return 0u;
					const std::uint32_t rgb = k_mc_xp_palette[ key - 'a' ];
					return IM_COL32( ( ( rgb >> 16 ) & 0xff ) * red / 255u, ( rgb >> 8 ) & 0xff, ( rgb & 0xff ) * blue / 255u, alpha );
				} );
			continue;
		}

		const bool smoke = particle.m_style == k_smoke_style;
		if ( particle.m_style < 0 )
			step_ball( particle, dt );
		else if ( smoke )
			step_smoke( particle, dt );
		else if ( particle.m_style == k_explode_style )
			step_explode( particle, dt );
		else
			step_soul( particle, dt );

		const float t = particle.m_age / particle.m_life;

		float alpha = particle.m_style < 0 ? std::clamp( ( 1.f - t ) / 0.25f, 0.f, 1.f )
		                                   : ( std::min )( particle.m_age / 0.1f, 1.f ) * std::pow( 1.f - t, 1.5f );
		if ( particle.m_style == 1 || particle.m_style == 2 )
			alpha *= rand_range( 0.55f, 1.f );
		else if ( particle.m_style == k_explode_style )
			alpha = std::clamp( ( 1.f - t ) / 0.3f, 0.f, 1.f );

		const float size = smoke ? particle.m_size * ( 1.f + 0.7f * t ) : particle.m_size;
		if ( alpha <= 0.01f )
			continue;

		const c_color& color = particle.m_color;
		if ( smoke ) {
			// slow swirl, half spin each way
			const float spin = particle.m_seed + particle.m_age * ( particle.m_seed < 0.5f ? 0.04f : -0.04f );
			kfx_quad( view, particle.m_pos, size, -1.f, -1.f, 1.f, 1.f, kfx_smoke, color.get_u32( alpha * 0.55f ), spin - std::floor( spin ) );
			continue;
		}
		if ( particle.m_style >= 0 ) {
			// m_seed = fixed random orientation
			kill_effects_shape( view, particle.m_pos, size, shape, color, glow ? &color : nullptr, alpha, particle.m_seed );
			continue;
		}
		kfx_quad( view, particle.m_pos, size, -1.f, -1.f, 1.f, 1.f, kfx_disc, color.get_u32( alpha ) );
		// up-left shine, 0.35 radius
		const c_color highlight( ( std::min )( 255, color[ 0 ] + 90 ), ( std::min )( 255, color[ 1 ] + 90 ), ( std::min )( 255, color[ 2 ] + 90 ),
		                         static_cast< int >( color[ 3 ] ) );
		kfx_quad( view, particle.m_pos, size, -0.7f, 0.f, 0.f, 0.7f, kfx_disc, highlight.get_u32( alpha * 0.8f ) );
	}

	g_kfx.erase( std::remove_if( g_kfx.begin( ), g_kfx.end( ), [ ]( const kfx_particle_t& p ) { return p.m_age >= p.m_life; } ), g_kfx.end( ) );
}
