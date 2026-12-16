#include "practice.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>

/* botox csgo dist_calc.cpp: distance calculator. game thread traces, paint projects, render draws.
   cs2: line traces only ( no brush plane queries, no tiny hull ray ) */
namespace
{
	constexpr float k_dist_calc_snap = 50.f;

	enum e_dc_probe { dc_probe_floor = 0, dc_probe_drop, dc_probe_wall };

	int g_dc_traces = 0;

	struct dist_t {
		std::string map{ };
		int count = 0;
		Vector3D a_aim{ }, a{ }, b{ };
		float block = 0.f, dz = 0.f, lj_max = -1.f, jb_max = -1.f;
	};
	dist_t s_dist{ };

	bool s_dist_prev = false;

	/* render thread copy: projected triangles + dashed line state */
	struct line_t {
		bool on = false;
		ImVec2 a{ }, b{ };
	};
	std::mutex s_line_mutex;
	line_t s_line{ };

	/* floor within 2u of at.z, a drop ( none / steep / step ), or inside a wall ( a wall is never an edge ) */
	e_dc_probe dc_probe( const Vector3D& at, float& z_out )
	{
		++g_dc_traces;
		CGameTrace tr{ };
		n_practice::trace( Vector3D( at.x, at.y, at.z + 4.f ), Vector3D( at.x, at.y, at.z - 6.f ), MASK_PLAYERSOLID, tr );
		if ( tr.AllSolid )
			return dc_probe_wall;
		if ( !tr.DidHit( ) || tr.Normal.z < 0.7f || std::fabs( tr.Position.z - at.z ) > 2.f )
			return dc_probe_drop;
		z_out = tr.Position.z;
		return dc_probe_floor;
	}

	float dc_edge_dist( const Vector3D& p, const Vector3D& dir, const float limit )
	{
		float z = p.z, lo = 0.f, hi = -1.f;
		for ( float s = 2.f;; s += 2.f ) {
			s                     = std::min( s, limit );
			const e_dc_probe kind = dc_probe( p + dir * s, z );
			if ( kind == dc_probe_wall )
				return -1.f;
			if ( kind == dc_probe_drop ) {
				hi = s;
				break;
			}
			lo = s;
			if ( s >= limit )
				return -1.f;
		}
		for ( int i = 0; i < 7; i++ ) {
			const float mid = 0.5f * ( lo + hi );
			( dc_probe( p + dir * mid, z ) == dc_probe_floor ? lo : hi ) = mid;
		}
		return lo;
	}

	float len2d( const Vector3D& v ) { return std::sqrt( v.x * v.x + v.y * v.y ); }

	Vector3D nearest_edge( const Vector3D& p, const float reach, const Vector3D& facing = { }, Vector3D* normal_out = nullptr )
	{
		float z = p.z;
		if ( dc_probe( p, z ) != dc_probe_floor )
			return p;

		const bool face      = len2d( facing ) > 0.5f;
		const auto dir_of    = []( const float yaw ) { return Vector3D( std::cos( yaw ), std::sin( yaw ), 0.f ); };
		constexpr int dirs   = 48;
		constexpr float step = 6.2831853f / dirs;

		float best = -1.f, best_yaw = 0.f, limit = reach;
		for ( int i = 0; i < dirs; i++ ) {
			const float yaw  = i * step;
			const Vector3D d = dir_of( yaw );
			if ( face && d.x * facing.x + d.y * facing.y <= 0.f )
				continue;
			const float dist = dc_edge_dist( p, d, limit );
			if ( dist >= 0.f && ( best < 0.f || dist < best ) ) {
				best     = dist;
				best_yaw = yaw;
				limit    = dist + 2.f;
			}
		}
		if ( best < 0.f )
			return p;

		const auto dist_at = [ & ]( const float yaw ) {
			const float dist = dc_edge_dist( p, dir_of( yaw ), limit );
			return dist < 0.f ? FLT_MAX : dist;
		};
		float lo = best_yaw - step, hi = best_yaw + step;
		for ( int i = 0; i < 10; i++ ) {
			const float m1 = lo + ( hi - lo ) / 3.f, m2 = hi - ( hi - lo ) / 3.f;
			if ( dist_at( m1 ) < dist_at( m2 ) )
				hi = m2;
			else
				lo = m1;
		}
		if ( const float yaw = 0.5f * ( lo + hi ), dist = dist_at( yaw ); dist <= best ) {
			best     = dist;
			best_yaw = yaw;
		}
		const Vector3D dir = dir_of( best_yaw );
		Vector3D edge      = p + dir * best;
		if ( dc_probe( edge, z ) == dc_probe_floor )
			edge.z = z;
		if ( normal_out )
			*normal_out = dir;
		return edge;
	}

	/* botox route_engine max_block on cs2 cvars: longest gap ( + 32 ) a full air strafe lj / jb clears landing dz higher.
	   ponytail: own vertical sim ( stand + in air duck lifts the feet 9u ), not the dropped route engine; re-verify on cs2 */
	float max_block( const bool jumpbug, const float dz, const float max_speed )
	{
		if ( max_speed <= 0.f )
			return -1.f;
		constexpr float dt  = 1.f / 64.f;
		const float gravity = n_practice::convar_float( "sv_gravity", 800.f );
		const float impulse = n_practice::convar_float( "sv_jump_impulse", 301.993377f );
		const float cap     = n_practice::convar_float( "sv_air_max_wishspeed", 30.f );
		const float a       = n_practice::convar_float( "sv_airaccelerate", 12.f ) * max_speed * dt;
		const float dot     = a >= cap ? 0.f : cap - a;

		float best = -1.f;
		for ( int variant = 0; variant < 2; ++variant ) {
			const float lift = variant == 1 ? 9.f : 0.f;
			float z = jumpbug ? 2.f - 0.01f : 0.f, vz = impulse;
			float vx = 1.1f * max_speed, vy = 0.f, x = 0.f;
			for ( int t = 0; t < 256; ++t ) {
				const float z0 = z, x0 = x;
				vz -= gravity * dt * 0.5f;
				z += vz * dt;
				vz -= gravity * dt * 0.5f;

				const float v = std::sqrt( vx * vx + vy * vy );
				const float c = std::clamp( dot / v, -1.f, 1.f ), sn = std::sqrt( 1.f - c * c );
				const float side = vy > 0.f ? -1.f : 1.f;
				const float wx = c * vx / v - side * sn * vy / v, wy = c * vy / v + side * sn * vx / v;
				const float add = std::min( a, cap - ( vx * wx + vy * wy ) );
				if ( add > 0.f ) {
					vx += add * wx;
					vy += add * wy;
				}
				x += vx * dt;

				if ( z0 + lift >= dz && z + lift < dz && vz < 0.f ) {
					best = std::max( best, x0 + ( x - x0 ) * ( z0 + lift - dz ) / ( z0 - z ) + 32.f );
					break;
				}
			}
		}
		return best;
	}

	Vector3D camera( )
	{
		if ( Interfaces::pCSGOInput )
			if ( const Vector3D* view = Interfaces::pCSGOInput->GetViewAngles( ) )
				return *view;
		return { };
	}

	bool aim_floor( C_CSPlayerPawn* pawn, CGameTrace& tr )
	{
		Vector3D forward{ };
		n_practice::angle_vectors( camera( ), &forward );
		const Vector3D eye = pawn->GetEyePosition( );
		n_practice::trace( eye, eye + forward * 8192.f, MASK_PLAYERSOLID, tr );
		return tr.DidHit( ) && tr.Normal.z >= 0.7f;
	}

	void dist_calc( CUserCmd* cmd, C_CSPlayerPawn* pawn )
	{
		auto& data            = s_dist;
		const std::string map = n_practice::map_name( );
		if ( !data.map.empty( ) && data.map != map )
			data = { };

		const bool down  = GET_VARIABLE( g_variables.m_dist_calc, bool ) && n_practice::bind_active( GET_VARIABLE( g_variables.m_dist_calc_key, key_bind_t ) );
		const bool press = down && !s_dist_prev;
		s_dist_prev      = down;
		if ( !press || !cmd || !pawn || !pawn->IsEntityAlive( ) )
			return;

		if ( data.count == 2 ) {
			data = { };
			movement_add_window( 3, "distance: cleared" );
			return;
		}

		CGameTrace tr{ };
		if ( !aim_floor( pawn, tr ) ) {
			movement_add_window( 3, "distance: aim at a floor" );
			return;
		}

		data.map          = map;
		g_dc_traces       = 0;
		const auto t_snap = std::chrono::steady_clock::now( );
		const auto log_cost = [ & ]( const char* pt ) {
			MESSAGE_INFO( "[f_practice] DC: %s traces=%d ms=%.2f", pt, g_dc_traces,
			              std::chrono::duration< double, std::milli >( std::chrono::steady_clock::now( ) - t_snap ).count( ) );
		};
		if ( data.count == 0 ) {
			data.a_aim = tr.Position;
			data.a     = nearest_edge( tr.Position, k_dist_calc_snap );
			log_cost( "A" );
			data.count = 1;
			movement_add_window( 3, "distance: point A set, aim at the landing and press again" );
			return;
		}

		Vector3D dir( tr.Position.x - data.a_aim.x, tr.Position.y - data.a_aim.y, 0.f );
		const float len = len2d( dir );
		if ( len < 1.f ) {
			movement_add_window( 3, "distance: B is on top of A" );
			return;
		}
		dir = dir / len;

		const auto snap = [ & ]( const Vector3D& aim, const Vector3D& facing, Vector3D& normal ) {
			const Vector3D edge = nearest_edge( aim, k_dist_calc_snap, facing, &normal );
			return edge.DistanceTo( aim ) > 0.f ? edge : nearest_edge( aim, k_dist_calc_snap, { }, &normal );
		};
		Vector3D na = dir, nb = dir * -1.f;
		data.a      = snap( data.a_aim, dir, na );
		data.b      = snap( tr.Position, dir * -1.f, nb );

		if ( na.x * nb.x + na.y * nb.y < -0.95f ) {
			const Vector3D tangent( -nb.y, nb.x, 0.f );
			const float along = ( data.b.x - data.a.x ) * tangent.x + ( data.b.y - data.a.y ) * tangent.y;
			Vector3D square   = data.b - tangent * along;
			square.z          = data.b.z;
			float z           = 0.f;
			if ( dc_probe( square - nb * 0.5f, z ) == dc_probe_floor )
				data.b = square;
		}
		log_cost( "B" );
		data.count = 2;
		data.block = len2d( Vector3D( data.b.x - data.a.x, data.b.y - data.a.y, 0.f ) );
		data.dz    = data.b.z - data.a.z;
		float max_speed = 250.f;
		if ( CPlayerMovementServices* ms = pawn->GetMovementServices( ); ms && ms->GetMaxSpeed( ) > 1.f )
			max_speed = ms->GetMaxSpeed( );
		data.lj_max = max_block( false, data.dz, max_speed );
		data.jb_max = max_block( true, data.dz, max_speed );
		MESSAGE_INFO( "[f_practice] DC: block=%.1f dz=%.1f maxspeed=%.1f lj=%.1f jb=%.1f", data.block, data.dz, max_speed, data.lj_max, data.jb_max );

		char buf[ 160 ]{ };
		sprintf_s( buf, "distance: %.1f block, dz %+.1f | lj %s | jb %s", data.block, data.dz,
		           data.lj_max < 0.f ? "too high" : data.block <= data.lj_max ? "yes" : "no", data.jb_max < 0.f ? "too high" : data.block <= data.jb_max ? "yes" : "no" );
		movement_add_window( 3, buf );
	}
}

void n_practice::dist_create_move( CUserCmd* cmd )
{
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	static std::uint32_t last  = 0;
	if ( cmd->CommandNumber == last )
		return;
	last = cmd->CommandNumber;
	dist_calc( cmd, pawn );
}

void n_practice::dist_paint( )
{
	C_CSPlayerPawn* const pawn = local_pawn( );
	line_t line{ };
	const bool alive = pawn && pawn->IsEntityAlive( );

	const auto& data = s_dist;
	if ( alive && GET_VARIABLE( g_variables.m_dist_calc, bool ) && data.count > 0 ) {
		const unsigned int accent = accent_u32( 1.f );
		ImVec2 sa{ }, sb{ };
		const bool on_a = w2s( data.a, sa );
		const bool on_b = data.count == 2 && w2s( data.b, sb );
		if ( on_a && on_b )
			line = { true, sa, sb };

		const auto marker = [ & ]( const ImVec2& p, const char* letter, const char* label ) {
			constexpr float radius = 11.f;
			dot( p, radius, accent );
			queue( [ p, letter, accent ]( ImDrawList* list ) {
				ImFont* font = g_render.m_fonts[ e_font_names::font_name_verdana_11 ];
				if ( !font )
					return;
				const float w = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, letter ).x;
				const ImVec2 at( p.x - w * 0.5f, p.y - font->FontSize * 0.5f - 1.f );
				list->AddText( font, font->FontSize, ImVec2( at.x + 1.f, at.y + 1.f ), IM_COL32( 0, 0, 0, 255 ), letter );
				list->AddText( font, font->FontSize, at, accent, letter );
			} );
			panel( p, label, { }, 1.f, true, radius + 4.f );
		};
		if ( on_a )
			marker( sa, "A", "takeoff" );
		ImVec2 mid{ };
		if ( data.count == 2 ) {
			if ( on_b )
				marker( sb, "B", "landing" );
			if ( w2s( ( data.a + data.b ) * 0.5f, mid ) ) {
				char buf[ 64 ]{ };
				std::vector< row_t > rows;
				sprintf_s( buf, "%.1f", data.block );
				rows.push_back( { "block", buf } );
				sprintf_s( buf, "%+.1f", data.dz );
				rows.push_back( { "dz", buf } );
				const auto verdict = [ & ]( const char* name, const float max ) {
					if ( max < 0.f ) {
						rows.push_back( { name, "no ( too high )", tone_grey } );
						return;
					}
					const bool yes = data.block <= max;
					sprintf_s( buf, "%s ( max %.1f )", yes ? "yes" : "no", max );
					rows.push_back( { name, buf, yes ? tone_accent : tone_grey } );
				};
				verdict( "lj", data.lj_max );
				verdict( "jb", data.jb_max );
				panel( mid, "distance", std::move( rows ), 1.f, false );
			}
		}
	}

	std::scoped_lock lock( s_line_mutex );
	s_line = line;
}

/* dashed a -> b line, under the markers' draw list order ( render thread, its own clock ) */
void n_practice::dist_render( ImDrawList* list )
{
	line_t line{ };
	{
		std::scoped_lock lock( s_line_mutex );
		line = s_line;
	}
	static float offset = 0.f;
	if ( line.on )
		dashed_line( list, line.a, line.b, offset );
}

void n_practice::dashed_line( ImDrawList* list, const ImVec2& sa, const ImVec2& sb, float& offset )
{
	offset = std::fmod( offset + 50.f * ImGui::GetIO( ).DeltaTime, 20.f );

	/* clip to screen: a point near the camera plane projects 1e6+ px away */
	const ImVec2 view = ImGui::GetIO( ).DisplaySize;
	const float dx = sb.x - sa.x, dy = sb.y - sa.y;
	const float p[ 4 ] = { -dx, dx, -dy, dy }, q[ 4 ] = { sa.x, view.x - sa.x, sa.y, view.y - sa.y };
	float t0 = 0.f, t1 = 1.f;
	for ( int i = 0; i < 4; i++ ) {
		if ( p[ i ] == 0.f ) {
			if ( q[ i ] < 0.f )
				t1 = -1.f;
		} else if ( p[ i ] < 0.f )
			t0 = std::max( t0, q[ i ] / p[ i ] );
		else
			t1 = std::min( t1, q[ i ] / p[ i ] );
	}
	const float l = std::sqrt( dx * dx + dy * dy );
	if ( t0 >= t1 || l <= 0.f )
		return;
	const auto at = [ & ]( const float t ) { return ImVec2( sa.x + dx * t, sa.y + dy * t ); };
	list->AddLine( at( t0 ), at( t1 ), IM_COL32( 0, 0, 0, 127 ), 3.f );
	constexpr float s       = 10.f;
	const unsigned int acc  = accent_u32( 1.f );
	const float lo = t0 * l, hi = t1 * l;
	for ( long long m = static_cast< long long >( ( lo + offset ) / s );; m++ ) {
		const float d0 = std::max( m * s - offset, lo ), d1 = std::min( ( m + 1 ) * s - offset, hi );
		if ( d0 >= hi )
			break;
		if ( d1 > d0 )
			list->AddLine( at( d0 / l ), at( d1 / l ), m % 2 == 0 ? acc : IM_COL32( 128, 128, 128, 255 ), 1.f );
	}
}

void n_practice::dist_level( )
{
	s_dist = { };
	std::scoped_lock lock( s_line_mutex );
	s_line = { };
}
