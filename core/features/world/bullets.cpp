#include "world_internal.h"
#include "../materials/materials.h"
#include "../../renderer/drawing.h"
#include "../hud/hud.h"
#include "../hud/vp_impacts.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>

/* own shots ( + visible teammates' bullet_impact ): tracer = eye -> first hit along the view ( traced client side when m_iShotsFired steps ), impact box there,
   world hit marker on player_hurt where we are the attacker, at own server impact on the victim ( else hit bone ). movement trail = segments of our own origin */
namespace
{
	struct tracer_t {
		Vector3D m_start{ }, m_end{ };
		float m_time = 0.f;
		bool m_team  = false;
	};

	struct point_t {
		Vector3D m_position{ };
		float m_time = 0.f;
	};

	struct segment_t {
		Vector3D m_from{ }, m_to{ };
		Colors m_color{ };
		float m_time = 0.f;
	};

	std::deque< tracer_t > g_tracers{ };
	std::deque< point_t > g_own_impacts{ }, g_boxes{ }, g_server_boxes{ }, g_markers{ };
	std::deque< segment_t > g_trail{ };

	int g_last_shots    = -1;
	Vector3D g_trail_last{ };
	bool g_trail_valid = false;

	constexpr float k_world_limit = 32768.f;

	bool sane_position( const Vector3D& p )
	{
		return std::isfinite( p.x ) && std::isfinite( p.y ) && std::isfinite( p.z ) && std::fabs( p.x ) < k_world_limit && std::fabs( p.y ) < k_world_limit &&
		       std::fabs( p.z ) < k_world_limit;
	}

	Colors to_colors( const c_color& color, const float alpha = 1.f )
	{
		return Colors( color[ 0 ], color[ 1 ], color[ 2 ], static_cast< int >( color[ 3 ] * std::clamp( alpha, 0.f, 1.f ) ) );
	}

	/* hidden end walked toward the shown one until it projects ( near plane clip, w is linear along the segment ) */
	bool project_segment( const Vector3D& a, const Vector3D& b, Vector2D& sa, Vector2D& sb )
	{
		const bool va = Math::WorldToScreen( a, sa ), vb = Math::WorldToScreen( b, sb );
		if ( va && vb )
			return true;
		if ( !va && !vb )
			return false;

		Vector3D hidden = va ? b : a, shown = va ? a : b;
		Vector2D out{ };
		bool found = false;
		for ( int i = 0; i < 16; i++ ) {
			const Vector3D mid = ( hidden + shown ) * 0.5f;
			Vector2D screen{ };
			if ( Math::WorldToScreen( mid, screen ) ) {
				shown = mid;
				out   = screen;
				found = true;
			} else
				hidden = mid;
		}
		if ( !found )
			return false;
		( va ? sb : sa ) = out;
		return true;
	}

	void draw_box( const Vector3D& center, const float size, const Colors& color )
	{
		Vector2D corner[ 8 ]{ };
		for ( int i = 0; i < 8; i++ ) {
			const Vector3D p( center.x + ( i & 1 ? size : -size ), center.y + ( i & 2 ? size : -size ), center.z + ( i & 4 ? size : -size ) );
			if ( !Math::WorldToScreen( p, corner[ i ] ) )
				return;
		}

		static constexpr int k_faces[ 6 ][ 4 ] = { { 0, 1, 3, 2 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 3, 7, 5 } };
		for ( const auto& f : k_faces ) {
			RenderStackSystem::Triangle::Fill( corner[ f[ 0 ] ], corner[ f[ 1 ] ], corner[ f[ 2 ] ], color );
			RenderStackSystem::Triangle::Fill( corner[ f[ 0 ] ], corner[ f[ 2 ] ], corner[ f[ 3 ] ], color );
		}

		const Colors edge( color.r, color.g, color.b, 255 );
		static constexpr int k_edges[ 12 ][ 2 ] = { { 0, 1 }, { 1, 3 }, { 3, 2 }, { 2, 0 }, { 4, 5 }, { 5, 7 },
			                                        { 7, 6 }, { 6, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
		for ( const auto& e : k_edges )
			RenderStackSystem::Line::Draw( corner[ e[ 0 ] ], corner[ e[ 1 ] ], edge );
	}

	template< class T >
	void push_capped( std::deque< T >& list, const T& item, const std::size_t cap )
	{
		list.push_back( item );
		while ( list.size( ) > cap )
			list.pop_front( );
	}

	/* tracer style 4 = velocity particle tracer ( spawned once, the vpcf fades itself ), 0..3 = screen beams below */
	constexpr int k_tracer_particle = 4;

	void add_tracer( const Vector3D& from, const Vector3D& to, const float now, const bool team )
	{
		if ( GET_VARIABLE( g_variables.m_bullet_tracers_sprite, int ) == k_tracer_particle ) {
			n_vp_impacts::particle_tracer( from, to,
			                               GET_VARIABLE( team ? g_variables.m_bullet_tracers_team_color : g_variables.m_bullet_tracers_local_color, c_color ),
			                               std::clamp( GET_VARIABLE( g_variables.m_bullet_tracers_life, float ), 0.1f, 10.f ) );
			return;
		}
		push_capped( g_tracers, tracer_t{ from, to, now, team }, 256 );
	}

	void on_shot( C_CSPlayerPawn* pawn )
	{
		const Vector3D* view = pawn->ViewAngles( );
		if ( !view )
			return;

		Vector3D forward{ };
		n_world::angle_vectors( *view, &forward, nullptr, nullptr );

		const Vector3D eye = pawn->GetEyePosition( );
		const Vector3D end = eye + forward * 8192.f;

		CGameTrace trace{ };
		n_world::trace_line( eye, end, pawn, trace );
		const Vector3D hit = eye + ( end - eye ) * std::clamp( trace.Fraction, 0.f, 1.f );
		if ( !sane_position( eye ) || !sane_position( hit ) )
			return;

		const float now = n_world::now( );

		if ( GET_VARIABLE( g_variables.m_bullet_impacts, bool ) )
			push_capped( g_boxes, point_t{ hit, now }, 256 );

		if ( GET_VARIABLE( g_variables.m_bullet_tracers, bool ) && GET_VARIABLE( g_variables.m_bullet_tracers_local, bool ) )
			add_tracer( eye, hit, now, false );
	}

	/* botox delusional / airplane trail: one segment per 4 u moved, so the count follows speed * life, not fps */
	void movement_trail( C_CSPlayerPawn* pawn )
	{
		constexpr float k_step     = 4.f;
		constexpr float k_teleport = 256.f;

		if ( !GET_VARIABLE( g_variables.m_movement_trail, bool ) ) {
			g_trail_valid = false;
			return;
		}

		CGameSceneNode* node = pawn->GetSceneNode( );
		if ( !node )
			return;

		const int move_type = pawn->GetMoveType( );
		const int flags     = pawn->GetFlags( );
		const bool skip     = move_type == MOVETYPE_LADDER || move_type == MOVETYPE_NOCLIP ||
		                  ( GET_VARIABLE( g_variables.m_movement_trail_air_only, bool ) && ( flags & FL_ONGROUND ) );

		const Vector3D origin = node->GetAbsOrigin( );
		if ( skip || !g_trail_valid ) {
			g_trail_last  = origin;
			g_trail_valid = !skip;
			return;
		}

		const float distance = origin.DistanceTo( g_trail_last );
		if ( distance < k_step )
			return;

		if ( distance > k_teleport || !sane_position( origin ) ) {
			g_trail_last = origin;
			return;
		}

		c_color color = GET_VARIABLE( ( flags & FL_DUCKING ) ? g_variables.m_movement_trail_crouch_color : g_variables.m_movement_trail_color, c_color );
		if ( GET_VARIABLE( g_variables.m_movement_trail_rainbow, bool ) ) {
			const float t      = n_world::now( ) * 1.5f;
			const auto channel = [ & ]( const float phase ) { return static_cast< int >( ( std::sin( t + phase ) + 1.f ) * 0.5f * 255.f ); };
			color              = c_color( channel( 0.f ), channel( 2.0943952f ), channel( 4.1887903f ), static_cast< int >( color[ 3 ] ) );
		}

		push_capped( g_trail, segment_t{ g_trail_last, origin, to_colors( color ), n_world::now( ) }, 4096 );
		g_trail_last = origin;
	}

	using n_materials::event_int;

	/* botox k_tracer_sprites ( purplelaser1, physbeam, laserbeam, white ) as screen line styles */
	void draw_beam( const Vector3D& a, const Vector3D& b, const Colors& color, const float width, const int sprite )
	{
		Vector2D sa{ }, sb{ };
		if ( !project_segment( a, b, sa, sb ) )
			return;

		const auto faded = [ & ]( const float alpha ) { return Colors( color.r, color.g, color.b, static_cast< int >( color.a * alpha ) ); };
		const auto whiter = [ & ]( const float t ) {
			return Colors( color.r + static_cast< int >( ( 255 - color.r ) * t ), color.g + static_cast< int >( ( 255 - color.g ) * t ),
			               color.b + static_cast< int >( ( 255 - color.b ) * t ), color.a );
		};

		switch ( std::clamp( sprite, 0, 3 ) ) {
		case 0:
			RenderStackSystem::Line::Draw( sa, sb, faded( 0.25f ), width * 3.f );
			RenderStackSystem::Line::Draw( sa, sb, faded( 0.5f ), width * 1.6f );
			RenderStackSystem::Line::Draw( sa, sb, whiter( 0.5f ), ( std::max )( width * 0.6f, 1.f ) );
			break;
		case 1: {
			const float dx = sb.x - sa.x, dy = sb.y - sa.y;
			const float length = std::sqrt( dx * dx + dy * dy );
			if ( length < 1.f )
				break;
			const float nx = -dy / length, ny = dx / length;
			const int steps = std::clamp( static_cast< int >( length / 12.f ), 2, 64 );
			const float phase = n_world::now( ) * 12.f;
			Vector2D last = sa;
			for ( int i = 1; i <= steps; i++ ) {
				const float t      = static_cast< float >( i ) / steps;
				const float wobble = i == steps ? 0.f : std::sin( phase + t * 18.f ) * width * 1.5f;
				const Vector2D p( sa.x + dx * t + nx * wobble, sa.y + dy * t + ny * wobble );
				RenderStackSystem::Line::Draw( last, p, faded( 0.6f ), width * 1.4f );
				RenderStackSystem::Line::Draw( last, p, whiter( 0.35f ), ( std::max )( width * 0.5f, 1.f ) );
				last = p;
			}
			break;
		}
		case 2:
			RenderStackSystem::Line::Draw( sa, sb, faded( 0.35f ), width * 2.f );
			RenderStackSystem::Line::Draw( sa, sb, color, width );
			break;
		default: RenderStackSystem::Line::Draw( sa, sb, color, width ); break;
		}
	}

	template< class T, class F >
	void expire( std::deque< T >& list, const float now, F&& life_of )
	{
		while ( !list.empty( ) && ( now - list.front( ).m_time >= life_of( list.front( ) ) || now < list.front( ).m_time ) )
			list.pop_front( );
	}
}

void n_world::bullets_frame( )
{
	C_CSPlayerPawn* pawn = local_pawn( );
	if ( !pawn || !pawn->IsEntityAlive( ) ) {
		g_last_shots  = -1;
		g_trail_valid = false;
		return;
	}

	/* demo: other player on screen now, his counter / place is no shot / step of the last one */
	static C_CSPlayerPawn* s_last_pawn = nullptr;
	if ( std::exchange( s_last_pawn, pawn ) != pawn ) {
		g_last_shots  = -1;
		g_trail_valid = false;
	}

	const int shots = pawn->GetShotsFired( );
	if ( g_last_shots >= 0 && shots > g_last_shots )
		on_shot( pawn );
	g_last_shots = shots;

	movement_trail( pawn );
}

/* bullet_impact ( f_materials registers the listener ): own = server impact box, teammate = tracer only while the shooter
   is in plain view ( world-only trace eye to eye ), so nothing behind a wall is ever drawn */
static void bullet_impact( void* event )
{
	C_CSPlayerPawn* local = n_world::local_pawn( );
	const int local_slot  = n_materials::local_slot( );
	const int slot        = event_int( event, "userid" );
	if ( !local || local_slot < 0 || slot < 0 || slot > 63 )
		return;

	const Vector3D position( n_materials::event_float( event, "x" ), n_materials::event_float( event, "y" ), n_materials::event_float( event, "z" ) );
	if ( !sane_position( position ) )
		return;

	const float now = n_world::now( );
	if ( slot == local_slot ) {
		push_capped( g_own_impacts, point_t{ position, now }, 64 );
		if ( GET_VARIABLE( g_variables.m_bullet_impacts, bool ) )
			push_capped( g_server_boxes, point_t{ position, now }, 256 );
		return;
	}

	if ( !GET_VARIABLE( g_variables.m_bullet_tracers, bool ) || !GET_VARIABLE( g_variables.m_bullet_tracers_team, bool ) || !local->IsEntityAlive( ) )
		return;

	auto* controller   = reinterpret_cast< CCSPlayerController* >( EntitySystem::GetEntityByIndex( slot + 1 ) );
	C_BaseEntity* pawn = controller ? EntitySystem::GetEntityByHandle( controller->GetPawnHandle( ) ) : nullptr;
	if ( !pawn || pawn == local || !pawn->IsEntityPlayer( ) || !pawn->IsEntityAlive( ) || pawn->GetTeamNum( ) != local->GetTeamNum( ) )
		return;

	const Vector3D from = pawn->GetEyePosition( );
	CGameTrace trace{ };
	n_world::trace_line( local->GetEyePosition( ), from, local, trace, MASK_SHOT_BRUSHONLY );
	if ( trace.Fraction < 0.99f || !sane_position( from ) )
		return;

	add_tracer( from, position, now, true );
}

void n_world::bullets_event( void* event, const char* name )
{
	n_vp_impacts::on_event( event, name );

	if ( std::strcmp( name, "bullet_impact" ) == 0 ) {
		bullet_impact( event );
		return;
	}

	if ( std::strcmp( name, "player_hurt" ) != 0 || !GET_VARIABLE( g_variables.m_world_hit_marker, bool ) )
		return;

	auto* controller = reinterpret_cast< C_BaseEntity* >( CCSPlayerController::GetLocalPlayer( ) );
	if ( !controller )
		return;

	/* event userid / attacker = player slot = controller entindex - 1 */
	const int local_slot = EntitySystem::GetEntityIndex( controller ) - 1;
	const int victim_slot = event_int( event, "userid" );
	if ( local_slot < 0 || event_int( event, "attacker" ) != local_slot || victim_slot == local_slot || victim_slot < 0 || victim_slot > 63 )
		return;

	auto* victim_controller = reinterpret_cast< CCSPlayerController* >( EntitySystem::GetEntityByIndex( victim_slot + 1 ) );
	C_BaseEntity* victim    = victim_controller ? EntitySystem::GetEntityByHandle( victim_controller->GetPawnHandle( ) ) : nullptr;
	Vector3D bone{ };
	if ( !victim || !n_hud::bone_position( victim, n_hud::hitgroup_bone( event_int( event, "hitgroup" ) ), bone ) || !sane_position( bone ) )
		return;

	/* bullet_impact can land after player_hurt in the same tick -> bone fallback */
	const float now     = n_world::now( );
	Vector3D position   = bone;
	float best_distance = 32.f;
	for ( const point_t& impact : g_own_impacts ) {
		const float distance = impact.m_position.DistanceTo( bone );
		if ( now - impact.m_time <= 0.5f && now >= impact.m_time && distance < best_distance ) {
			best_distance = distance;
			position      = impact.m_position;
		}
	}

	push_capped( g_markers, point_t{ position, now }, 32 );
}

void n_world::bullets_paint( )
{
	n_vp_impacts::on_paint( );
	const float now = n_world::now( );

	if ( !GET_VARIABLE( g_variables.m_bullet_tracers, bool ) )
		g_tracers.clear( );
	if ( !GET_VARIABLE( g_variables.m_bullet_impacts, bool ) ) {
		g_boxes.clear( );
		g_server_boxes.clear( );
	}
	if ( !GET_VARIABLE( g_variables.m_world_hit_marker, bool ) )
		g_markers.clear( );
	if ( !GET_VARIABLE( g_variables.m_movement_trail, bool ) )
		g_trail.clear( );

	if ( !ImGui::GetCurrentContext( ) || !local_pawn( ) )
		return;

	{
		const float life  = std::clamp( GET_VARIABLE( g_variables.m_bullet_tracers_life, float ), 0.1f, 10.f );
		const float width = std::clamp( GET_VARIABLE( g_variables.m_bullet_tracers_width, float ), 0.5f, 10.f );
		const Colors color = to_colors( GET_VARIABLE( g_variables.m_bullet_tracers_local_color, c_color ) );
		const Colors team  = to_colors( GET_VARIABLE( g_variables.m_bullet_tracers_team_color, c_color ) );
		const int sprite   = GET_VARIABLE( g_variables.m_bullet_tracers_sprite, int );
		const bool team_on = GET_VARIABLE( g_variables.m_bullet_tracers_team, bool );
		expire( g_tracers, now, [ & ]( const tracer_t& ) { return life; } );
		for ( const tracer_t& tracer : g_tracers )
			if ( !tracer.m_team || team_on )
				draw_beam( tracer.m_start, tracer.m_end, tracer.m_team ? team : color, width, sprite );
	}

	{
		const float size     = std::clamp( GET_VARIABLE( g_variables.m_bullet_impacts_size, float ), 0.5f, 10.f );
		const float duration = std::clamp( GET_VARIABLE( g_variables.m_bullet_impacts_duration, float ), 0.1f, 30.f );
		const Colors color   = to_colors( GET_VARIABLE( g_variables.m_bullet_impacts_client_color, c_color ) );
		const Colors server  = to_colors( GET_VARIABLE( g_variables.m_bullet_impacts_server_color, c_color ) );
		expire( g_boxes, now, [ & ]( const point_t& ) { return duration; } );
		expire( g_server_boxes, now, [ & ]( const point_t& ) { return duration; } );
		for ( const point_t& box : g_boxes )
			draw_box( box.m_position, size, color );
		for ( const point_t& box : g_server_boxes )
			draw_box( box.m_position, size, server );
	}

	{
		constexpr float k_gap = 2.f;
		const float duration  = ( std::max )( GET_VARIABLE( g_variables.m_world_hit_marker_duration, float ), 0.1f );
		const float size      = GET_VARIABLE( g_variables.m_world_hit_marker_size, float );
		const c_color color   = GET_VARIABLE( g_variables.m_world_hit_marker_color, c_color );
		expire( g_markers, now, [ & ]( const point_t& ) { return duration; } );
		for ( const point_t& marker : g_markers ) {
			Vector2D screen{ };
			if ( !Math::WorldToScreen( marker.m_position, screen ) )
				continue;
			const float fraction = ( now - marker.m_time ) / duration;
			const Colors u       = to_colors( color, fraction < 0.7f ? 1.f : 1.f - ( fraction - 0.7f ) / 0.3f );
			for ( const float sx : { -1.f, 1.f } )
				for ( const float sy : { -1.f, 1.f } )
					RenderStackSystem::Line::Draw( Vector2D( screen.x + sx * k_gap, screen.y + sy * k_gap ),
					                               Vector2D( screen.x + sx * ( k_gap + size ), screen.y + sy * ( k_gap + size ) ), u, 1.f );
		}
	}

	{
		const float life  = std::clamp( GET_VARIABLE( g_variables.m_movement_trail_life, float ), 0.1f, 10.f );
		const float width = std::clamp( GET_VARIABLE( g_variables.m_movement_trail_width, float ), 0.5f, 20.f );
		const int sprite  = GET_VARIABLE( g_variables.m_movement_trail_sprite, int );
		expire( g_trail, now, [ & ]( const segment_t& ) { return life; } );
		for ( const segment_t& segment : g_trail )
			draw_beam( segment.m_from, segment.m_to, segment.m_color, width, sprite );
	}
}

void n_world::bullets_reset( )
{
	n_vp_impacts::reset( );
	g_tracers.clear( );
	g_own_impacts.clear( );
	g_boxes.clear( );
	g_server_boxes.clear( );
	g_markers.clear( );
	g_trail.clear( );
	g_last_shots  = -1;
	g_trail_valid = false;
}
