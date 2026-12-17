#include "practice.h"
#include "../movement/finder/pixel_finder_scan.h"
#include "../movement/leg_surf/leg_surf.h"
#include "../../utils/perf.h"

#include <algorithm>
#include <cmath>

/* botox csgo pixel finder: hold the key on a wall, drag up / down, let go: the seams on that line that hold a trick get a ring.
   game thread only ( create_move scans, paint queues the draws ) */
namespace
{
	constexpr float k_dot_size   = 9.f;
	constexpr float k_hover_size = 12.f;
	constexpr float k_fade_time  = 0.5f;
	constexpr float k_top        = -3.14159265f * 0.5f;
	constexpr float k_turn       = 6.2831853f;
	constexpr float k_same_xy    = 2.f;
	constexpr float k_same_z     = 0.5f;
	constexpr float k_max_span   = 1024.f;
	constexpr float k_slack      = 2.f;
	constexpr float k_line_piece = 16.f;
	constexpr double k_step_ms   = 6.0;
	constexpr const char* k_names[ Finder::KINDS ] = { "texturebug", "bounce", "headsurf" };

	struct ring_t {
		Finder::Dot dot;
		std::size_t index = 0;
		float progress = 0.f, size = 0.f;
		bool gone = false;
	};
	struct group_t {
		Vector3D pos;
		ring_t* ring[ Finder::KINDS ]{ };
		int kinds      = 0;
		float progress = 0.f, size = 0.f;
		bool live = false, drawn = false;
		ImVec2 screen{ };
	};
	struct segment_t {
		ImVec2 a, b;
		ImU32 color;
	};

	Finder::Scan s_scan;
	std::vector< ring_t > s_rings;
	std::size_t s_added = 0;
	bool s_held = false, s_drag = false;
	Vector3D s_start, s_end, s_normal;

	bool kind_on( const int kind )
	{
		return kind == Finder::Texturebug ? GET_VARIABLE( g_variables.m_pixel_finder_texturebugs, bool )
		       : kind == Finder::Bounce   ? GET_VARIABLE( g_variables.m_pixel_finder_bounces, bool )
		                                  : GET_VARIABLE( g_variables.m_pixel_finder_headsurfs, bool );
	}

	ImU32 kind_color( const int kind, const float alpha )
	{
		return ( kind == Finder::Texturebug ? GET_VARIABLE( g_variables.m_pixel_finder_texturebugs_color, c_color )
		         : kind == Finder::Bounce   ? GET_VARIABLE( g_variables.m_pixel_finder_bounces_color, c_color )
		                                    : GET_VARIABLE( g_variables.m_pixel_finder_headsurfs_color, c_color ) )
			.get_u32( alpha );
	}

	void forget_scan( )
	{
		s_scan.Stop( );
		s_scan.Dots.clear( );
		for ( auto& r : s_rings )
			r.gone = true;
		s_added = 0;
		s_drag  = false;
	}

	void press( const Vector3D& eye, const Vector3D& dir )
	{
		forget_scan( );
		CGameTrace tr{ };
		n_practice::trace( eye, eye + dir * 6000.f, MASK_PLAYERSOLID_BRUSHONLY, tr );
		const float flat = std::hypot( tr.Normal.x, tr.Normal.y );
		if ( !tr.DidHit( ) || tr.AllSolid || flat < 0.7f ) {
			movement_add_window( 3, "pixel finder: aim at a wall" );
			return;
		}
		float nx = tr.Normal.x / flat, ny = tr.Normal.y / flat;
		TrickCore::SnapAxis( nx, ny );
		s_normal = Vector3D( nx, ny, 0.f );
		s_start = s_end = tr.Position;
		s_drag          = true;
	}

	/* the line stays on the aimed column, the view only moves its end up and down */
	void drag( const Vector3D& eye, const Vector3D& dir )
	{
		const float into = dir.x * s_normal.x + dir.y * s_normal.y;
		if ( into > -0.01f )
			return;
		const float t = ( ( s_start.x - eye.x ) * s_normal.x + ( s_start.y - eye.y ) * s_normal.y ) / into;
		s_end.z       = std::clamp( eye.z + dir.z * t, s_start.z - k_max_span, s_start.z + k_max_span );
	}

	void release( const Vector3D& eye )
	{
		s_drag                           = false;
		const bool kinds[ Finder::KINDS ] = { kind_on( 0 ), kind_on( 1 ), kind_on( 2 ) };
		s_scan.Start( eye, s_start, s_normal, std::min( s_start.z, s_end.z ) - k_slack, std::max( s_start.z, s_end.z ) + k_slack, kinds,
		              GET_VARIABLE( g_variables.m_pixel_finder_length, bool ) );
		MESSAGE_INFO( "[finder] scan z %.2f..%.2f at %.2f %.2f n %.4f %.4f", std::min( s_start.z, s_end.z ), std::max( s_start.z, s_end.z ), s_start.x, s_start.y, s_normal.x,
		              s_normal.y );
	}

	void finished( )
	{
		int found[ Finder::KINDS ]{ };
		for ( const auto& d : s_scan.Dots ) {
			++found[ d.Type ];
			MESSAGE_INFO( "[finder] %s%s%s z %.4f at %.2f %.2f, length %.0f..%.0f", k_names[ d.Type ], d.HeadLine ? " head" : " feet", d.Ducked ? " ducked" : "", d.At.z, d.At.x, d.At.y,
			              d.From, d.To );
		}
		MESSAGE_INFO( "[finder] done: %d walls, %d edges, %d spots, %d sims, %.1f ms", s_scan.ColumnCount( ), s_scan.EdgeCount( ), static_cast< int >( s_scan.Dots.size( ) ), s_scan.Sims, s_scan.SpentMs );

		std::string text;
		for ( int k = 0; k < Finder::KINDS; ++k )
			if ( found[ k ] )
				text += ( text.empty( ) ? "" : ", " ) + std::to_string( found[ k ] ) + " " + k_names[ k ] + ( found[ k ] > 1 ? "s" : "" );
		movement_add_window( 3, "pixel finder: " + ( text.empty( ) ? std::string( "nothing on this line" ) : text ) );
	}

	/* one line per seam, its pieces take turns in the colours of the tricks that go on there */
	void add_length( const group_t& g, std::vector< segment_t >& out )
	{
		float from = 0.f, to = 0.f;
		for ( const ring_t* r : g.ring )
			if ( r ) {
				from = std::min( from, r->dot.From );
				to   = std::max( to, r->dot.To );
			}
		int piece = 0;
		for ( float at = from; at < to - 0.01f; at += k_line_piece, ++piece ) {
			const float end = std::min( at + k_line_piece, to ), mid = 0.5f * ( at + end );
			const ring_t* on[ Finder::KINDS ]{ };
			int count = 0;
			for ( const ring_t* r : g.ring )
				if ( r && r->dot.From < r->dot.To && r->dot.From <= mid && mid <= r->dot.To )
					on[ count++ ] = r;
			if ( !count )
				continue;
			const ring_t* const r = on[ piece % count ];
			const float length    = r->dot.To - r->dot.From;
			const auto point      = [ & ]( const float x ) { return r->dot.A + ( r->dot.B - r->dot.A ) * ( ( std::clamp( x, r->dot.From, r->dot.To ) - r->dot.From ) / length ); };
			ImVec2 a{ }, b{ };
			if ( n_practice::w2s( point( at ), a ) && n_practice::w2s( point( end ), b ) )
				out.push_back( { a, b, kind_color( r->dot.Type, r->progress * 0.86f ) } );
		}
	}
}

void n_practice::finder_create_move( CUserCmd* cmd )
{
	static std::uint32_t last = 0;
	if ( cmd->CommandNumber == last )
		return;
	last = cmd->CommandNumber;

	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	const bool on              = GET_VARIABLE( g_variables.m_pixel_finder, bool ) && pawn && pawn->IsEntityAlive( );
	const bool held            = on && bind_active( GET_VARIABLE( g_variables.m_pixel_finder_key, key_bind_t ) );
	const bool pressed         = held && !s_held;
	s_held                     = held;
	if ( !on ) {
		s_scan.Stop( );
		s_drag = false;
		return;
	}

	if ( pressed || s_drag ) {
		const Vector3D* const view = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
		Vector3D dir{ };
		angle_vectors( view ? *view : Vector3D{ }, &dir );
		const Vector3D eye = pawn->GetEyePosition( );
		if ( pressed )
			press( eye, dir );
		else if ( held )
			drag( eye, dir );
		else
			release( eye );
	}

	/* a ride needs the cmd's time itself */
	if ( !s_scan.Busy( ) || MovementInternal::LegSurfActive )
		return;
	PERF_SCOPE( "cm pixel finder" );
	if ( !s_scan.Step( k_step_ms ) )
		finished( );
}

void n_practice::finder_paint( )
{
	if ( !GET_VARIABLE( g_variables.m_pixel_finder, bool ) ) {
		forget_scan( );
		s_rings.clear( );
		return;
	}

	static float before = now( );
	const float time = now( ), dt = std::clamp( time - before, 0.f, 0.1f );
	before = time;

	for ( ; s_added < s_scan.Dots.size( ); ++s_added )
		s_rings.push_back( { s_scan.Dots[ s_added ], s_added } );
	for ( auto& r : s_rings ) {
		if ( !r.gone && r.index < s_scan.Dots.size( ) )
			r.dot = s_scan.Dots[ r.index ];
		r.progress = std::clamp( r.progress + ( r.gone ? -dt : dt ) / k_fade_time, 0.f, 1.f );
	}
	std::erase_if( s_rings, []( const ring_t& r ) { return r.gone && r.progress <= 0.f; } );

	std::vector< group_t > groups;
	for ( auto& r : s_rings ) {
		if ( !kind_on( r.dot.Type ) )
			continue;
		const Vector3D& p = r.dot.At;
		auto g            = std::find_if( groups.begin( ), groups.end( ), [ & ]( const group_t& q ) {
			return !q.ring[ r.dot.Type ] && std::fabs( q.pos.z - p.z ) < k_same_z && std::hypot( q.pos.x - p.x, q.pos.y - p.y ) < k_same_xy;
		} );
		if ( g == groups.end( ) ) {
			g      = groups.emplace( groups.end( ) );
			g->pos = p;
		}
		g->ring[ r.dot.Type ] = &r;
		++g->kinds;
		g->progress = std::max( g->progress, r.progress );
		g->live |= !r.gone;
	}

	/* the live ring nearest the crosshair grows and names its tricks */
	const ImVec2 view = ImGui::GetIO( ).DisplaySize;
	const group_t* hovered = nullptr;
	float nearest          = k_dot_size * k_dot_size;
	for ( auto& g : groups ) {
		g.drawn = w2s( g.pos, g.screen );
		const float dx = g.screen.x - view.x * 0.5f, dy = g.screen.y - view.y * 0.5f, d = dx * dx + dy * dy;
		if ( g.drawn && g.live && d <= nearest ) {
			nearest = d;
			hovered = &g;
		}
	}

	std::vector< segment_t > segments;
	if ( GET_VARIABLE( g_variables.m_pixel_finder_length, bool ) )
		for ( const auto& g : groups )
			add_length( g, segments );
	if ( !segments.empty( ) )
		queue( [ segments = std::move( segments ) ]( ImDrawList* list ) {
			for ( const auto& s : segments )
				list->AddLine( s.a, s.b, s.color, 1.f );
		} );

	const float ease = 1.f - std::exp( -5.f * dt );
	for ( auto& g : groups ) {
		struct arc_t {
			float a0 = 0.f, a1 = 0.f;
			ImU32 color = 0;
		} arcs[ Finder::KINDS ]{ };
		int slot = 0;
		for ( ring_t* r : g.ring ) {
			if ( !r )
				continue;
			r->size += ( ( &g == hovered ? k_hover_size : k_dot_size ) * r->progress - r->size ) * ease;
			g.size       = std::max( g.size, r->size );
			const float a0 = k_top + static_cast< float >( slot ) * k_turn / static_cast< float >( g.kinds );
			arcs[ slot++ ] = { a0, a0 + k_turn / static_cast< float >( g.kinds ), kind_color( r->dot.Type, r->progress ) };
		}
		if ( !g.drawn || g.size <= 0.f )
			continue;
		queue( [ centre = g.screen, size = g.size, fill = IM_COL32( 0, 0, 0, static_cast< int >( g.progress * 102.f ) ), count = g.kinds, arcs ]( ImDrawList* list ) {
			list->AddCircleFilled( centre, size, fill );
			if ( count == 1 ) {
				list->AddCircle( centre, size, arcs[ 0 ].color, 32, 1.f );
				return;
			}
			for ( int i = 0; i < count; ++i ) {
				list->PathArcTo( centre, size, arcs[ i ].a0, arcs[ i ].a1, 32 / count );
				list->PathStroke( arcs[ i ].color, 0, 1.f );
			}
		} );
	}

	if ( hovered ) {
		std::vector< row_t > rows;
		for ( const ring_t* r : hovered->ring )
			if ( r )
				rows.push_back( { k_names[ r->dot.Type ], r->dot.Ducked ? "ducked" : "standing" } );
		panel( hovered->screen, "point",std::move( rows ), hovered->progress, true, k_hover_size + 4.f );
	}

	/* the dragged line, and while the scan looks at it */
	ImVec2 a{ }, b{ };
	if ( ( s_drag || ( s_scan.Busy( ) && s_scan.Progress( ) < 1.f ) ) && w2s( s_start, a ) && w2s( s_end, b ) )
		queue( [ a, b ]( ImDrawList* list ) {
			static float offset = 0.f;
			dashed_line( list, a, b, offset );
		} );
}

void n_practice::finder_level( )
{
	forget_scan( );
	s_rings.clear( );
}
