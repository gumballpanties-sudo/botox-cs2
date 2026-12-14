#pragma once

// edgebug scout: steer shapes flown on AirModel ( the game's air tick, bit exact, one to three traces ) instead of the game's
// RunCommand ( ~23 us a tick + ~38 us a run ): hundreds of falls per cmd where the native search fits five to ten. An eb sits
// between a fall that lands on a lip and the next one that misses it, so every shape is a grid on one amount, bisected where the
// outcome flips. Finds are only proposals: edgebug.cpp runs each one through the game before it is a plan.

#include "../shared/air_model.h"
#include "eb_logic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace EdgeBugLogic
{
	struct ScoutStep
	{
		float yaw = 0.f; // where the push goes
		bool push = false;
	};

	// z part of a stance change as the game did it: state after tick i
	struct ScoutStance
	{
		float z = 0.f, vz = 0.f, rest = 0.f;
		bool ducked = false;
	};

	struct Scout
	{
		AirModel::Rules rules;
		AirModel::Player root;
		std::vector< ScoutStance > stance; // first ticks of the stance ( empty = the one you are in )
		int limit = 0;                     // window
		float horizon = 1.f, half_gravity = 6.25f;
		float course_yaw = 0.f, cone = 180.f;
		bool course_valid = false;
		int runs = 0, ticks = 0;
		int touch_tick = -1;               // latest landing that met its lip
		// mouse rate ( murky extended paths ): your keys held toward rate_yaw, turning s x rate_turn a tick. 0 = shapes
		float rate_turn = 0.f, rate_yaw = 0.f;

		std::array< ScoutStep, 129 > steps{ };

		enum class End { open, land, bug };
		struct Out
		{
			End end = End::open;
			int tick = -1;  // of the bug / landing
			float z = 0.f;
			bool touch = false; // landing: met the lip in its last tick. Without = the ground check's 2 u reached it: no eb on that lip in this stance
		};

		// one tick's push; the player is at the start of tick i
		void steer( const Shape shape, const float side, const float s, const int i, const AirModel::Player& p, float& x, float& y )
		{
			ScoutStep& step   = steps[ i ];
			step              = { };
			x = y             = 0.f;
			if ( rate_turn != 0.f ) {
				step.yaw  = std::remainder( rate_yaw + std::clamp( rate_turn * s * static_cast< float >( i + 1 ), -179.f, 179.f ), 360.f );
				step.push = true;
				x         = std::cos( step.yaw / k_rad2deg );
				y         = std::sin( step.yaw / k_rad2deg );
				return;
			}
			const float speed = std::sqrt( p.Velocity.x * p.Velocity.x + p.Velocity.y * p.Velocity.y );
			const float push  = shape_push( shape, side, s, horizon, i, rules.AirWishSpeed );
			if ( std::fabs( push ) < 0.01f || speed < 1.f )
				return;
			const float path = std::atan2( p.Velocity.y, p.Velocity.x ) * k_rad2deg;
			const float off  = push_angle( push, speed, rules.AirWishSpeed );
			step.yaw         = commit_yaw( path + ( push > 0.f ? -off : off ), 1, 0, path, course_yaw, course_valid, cone, speed );
			step.push        = true;
			x                = std::cos( step.yaw / k_rad2deg );
			y                = std::sin( step.yaw / k_rad2deg );
		}

		Out run( const Shape shape, const float side, const float s )
		{
			runs++;
			AirModel::Player p = root;
			int chunk          = 8;
			for ( int i = 0; i < limit; ) {
				// free flight, then one sweep over the whole chunk: the hull grown by how far the ticks leave its straight line
				const int stance_end      = static_cast< int >( stance.size( ) );
				const int n               = std::min( chunk, ( i < stance_end ? stance_end : limit ) - i );
				const AirModel::Player at = p;
				std::array< Vector3D, 129 > path;
				bool stance_change = false;
				for ( int k = 0; k < n; k++ ) {
					float x, y;
					steer( shape, side, s, i + k, p, x, y );
					AirModel::Free( rules, p, x, y, steps[ i + k ].push ? 1.f : 0.f );
					if ( i + k < stance_end ) {
						const ScoutStance& was = stance[ i + k ];
						stance_change          = stance_change || was.ducked != p.Ducked;
						p.Origin.z             = was.z;
						p.Velocity.z           = was.vz;
						p.Remainder            = was.rest;
						p.Ducked               = was.ducked;
					}
					path[ k ] = p.Origin;
				}
				ticks += n;
				if ( stance_change ) { // the game's own run had nothing under it there
					i += n;
					continue;
				}
				Vector3D mins = rules.Mins, maxs = rules.Maxs;
				maxs.z = p.Ducked ? 54.f : 72.f;
				for ( int k = 0; k + 1 < n; k++ ) {
					const float f = static_cast< float >( k + 1 ) / static_cast< float >( n );
					const Vector3D d( path[ k ].x - ( at.Origin.x + ( p.Origin.x - at.Origin.x ) * f ), path[ k ].y - ( at.Origin.y + ( p.Origin.y - at.Origin.y ) * f ),
					                  path[ k ].z - ( at.Origin.z + ( p.Origin.z - at.Origin.z ) * f ) );
					mins = Vector3D( std::min( mins.x, rules.Mins.x + d.x ), std::min( mins.y, rules.Mins.y + d.y ), std::min( mins.z, rules.Mins.z + d.z ) );
					maxs = Vector3D( std::max( maxs.x, rules.Maxs.x + d.x ), std::max( maxs.y, rules.Maxs.y + d.y ), maxs.z + std::max( 0.f, d.z ) );
				}
				constexpr float k_slack = 0.05f;
				CGameTrace tr{ };
				const bool clear = TrickCore::TraceHull( "eb scout", at.Origin, p.Origin, Vector3D( mins.x - k_slack, mins.y - k_slack, mins.z - 2.f - k_slack ),
				                                         Vector3D( maxs.x + k_slack, maxs.y + k_slack, maxs.z + k_slack ), tr ) &&
				                   tr.Fraction >= 1.f && !TrickCore::StartSolid( tr );
				if ( clear ) {
					i += n;
					chunk = std::min( 16, chunk * 2 );
					continue;
				}
				p = at;
				if ( n > 1 ) {
					chunk = n / 2;
					continue;
				}
				float x, y;
				steer( shape, side, s, i, p, x, y );
				AirModel::Tick( rules, p, x, y, steps[ i ].push ? 1.f : 0.f );
				if ( p.OnGround ) {
					if ( p.Touched )
						touch_tick = std::max( touch_tick, i );
					return { End::land, i, p.Origin.z, p.Touched };
				}
				if ( p.Touched && at.Velocity.z < -15.f &&
				     physical_bug( at.Velocity.z, p.Velocity.z, half_gravity, TrickCore::Length2D( at.Velocity ), TrickCore::Length2D( p.Velocity ) ) )
					return { End::bug, i, p.Origin.z };
				if ( p.Velocity.z > 0.f )
					return { };
				i++;
				chunk = 2;
			}
			return { };
		}

		// one shape to one side: effort from .. to in `grid` steps, bisect every flip. `expired` ends it, `found( out, steps )` true = enough
		template < class Expired, class Found >
		void search( const Shape shape, const float side, const float from, const float to, const int grid, const float shift, const int bisect, Expired&& expired, Found&& found )
		{
			// the same side of a lip: both land at one height, or neither lands
			const auto same = []( const Out& a, const Out& b ) {
				return ( a.end == End::land ) == ( b.end == End::land ) && ( a.end != End::land || std::fabs( a.z - b.z ) < 1.f );
			};
			// the lip of a flip ( the higher landing ) can give an eb at all
			const auto live = []( const Out& a, const Out& b ) {
				const Out& lip = b.end != End::land || ( a.end == End::land && a.z > b.z ) ? a : b;
				return lip.touch;
			};
			const auto hit = [ & ]( float bug, float lo, float hi, Out at ) {
				// the middle of the window: the steer that forgives most. `bug` stays inside it
				for ( const float way : { lo, hi } ) {
					float in = bug, out = way;
					for ( int k = 0; k < 3 && !expired( ); k++ ) {
						const float mid = 0.5f * ( in + out );
						const Out r     = run( shape, side, mid );
						( r.end == End::bug && r.tick == at.tick ? in : out ) = mid;
					}
					( way == lo ? lo : hi ) = in;
				}
				const Out mid = run( shape, side, 0.5f * ( lo + hi ) );
				if ( mid.end == End::bug && found( mid, steps ) )
					return true;
				const Out raw = run( shape, side, bug );
				return raw.end == End::bug && found( raw, steps );
			};
			Out last;
			float last_s = 0.f;
			for ( int g = 0; g <= grid && !expired( ); g++ ) {
				const float s = g == 0 || g == grid ? ( g ? to : from ) : from + ( to - from ) * ( static_cast< float >( g ) + shift ) / static_cast< float >( grid );
				const Out out = run( shape, side, s );
				if ( out.end == End::bug ) {
					if ( hit( s, g ? last_s : s, s, out ) )
						return;
				} else if ( g && last.end != End::bug && !same( last, out ) && live( last, out ) ) {
					Out a = last, b = out;
					float sa = last_s, sb = s;
					for ( int k = 0; k < bisect && !expired( ); k++ ) {
						const float mid = 0.5f * ( sa + sb );
						const Out m     = run( shape, side, mid );
						if ( m.end == End::bug ) {
							if ( hit( mid, sa, sb, m ) )
								return;
							break;
						}
						if ( same( m, a ) ) {
							sa = mid;
							a  = m;
						} else {
							sb = mid;
							b  = m;
						}
					}
				}
				last   = out;
				last_s = s;
			}
		}
	};
}
