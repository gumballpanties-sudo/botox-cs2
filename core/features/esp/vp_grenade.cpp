#define NOMINMAX
#include "vp_grenade.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu_deps.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/globals.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../prediction/prediction.h"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

bool view_is_mirroring( );                   // view.cpp
void view_screen_size( float& w, float& h ); // view.cpp
float view_overlay_x( float x );             // view.cpp
float view_screen_x( float x );              // view.cpp

namespace
{
	constexpr float k_pi  = 3.14159265358979323846f;
	constexpr float k_pi2 = k_pi * 2.f;

	bool copy( std::uintptr_t source, void* out, std::size_t size )
	{
		if ( !source )
			return false;
		__try {
			std::memcpy( out, reinterpret_cast< const void* >( source ), size );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}
	template< class T >
	bool at( std::uintptr_t source, T& value ) { return copy( source, &value, sizeof( value ) ); }

	template< class T >
	bool field( const void* base, const char* cls, const char* name, T& out )
	{
		const std::uint32_t off = base ? SchemaManager::GetOffset( cls, name ) : 0;
		return off && at( reinterpret_cast< std::uintptr_t >( base ) + off, out );
	}

	const char* class_name( C_BaseEntity* entity )
	{
		const CSchemaClassBinding* const binding = entity ? entity->GetSchemaClassBinding( ) : nullptr;
		return binding ? binding->szName : nullptr;
	}

	using clock_t_ = std::chrono::steady_clock;
	float seconds_since( const clock_t_::time_point t ) { return std::chrono::duration< float >( clock_t_::now( ) - t ).count( ); }

	/* same view matrix esp_grenades w2s_clamped reads */
	const float* view_matrix( )
	{
		static const float* view = reinterpret_cast< const float* >(
			Utils::Memory::RelativeAddress( Utils::Memory::SignatureScan( "client.dll", "48 8D 0D ? ? ? ? 48 89 44 24 ? 48 89 4C 24 ? 4C 8D 0D" ), 3, 7 ) );
		return view;
	}

	/* ---- Mori grenade_area_geometry.h ---- */
	namespace area
	{
		struct Point { float x{ }, y{ }, z{ }; };
		inline Point operator+( Point a, Point b ) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		inline Point operator-( Point a, Point b ) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		inline Point operator*( Point a, float v ) { return { a.x * v, a.y * v, a.z * v }; }
		inline float dot( Point a, Point b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }
		inline Point cross( Point a, Point b ) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
		inline Point unit( Point a )
		{
			const float n = std::sqrt( dot( a, a ) );
			return n > .001f ? a * ( 1 / n ) : Point{ 0, 0, 1 };
		}
		inline bool finite( Point p )
		{
			return std::isfinite( p.x ) && std::isfinite( p.y ) && std::isfinite( p.z ) && std::abs( p.x ) < 1e6f && std::abs( p.y ) < 1e6f && std::abs( p.z ) < 1e6f;
		}
		struct Segment { Point a, b; };
		struct Patch { Point position, normal{ 0, 0, 1 }; float radius{ }; };

		std::vector< Segment > fire_outline( std::span< const Patch > patches )
		{
			std::vector< Segment > result;
			result.reserve( patches.size( ) * 32 );
			for ( unsigned i = 0; i < patches.size( ); ++i ) {
				const auto& p = patches[ i ];
				if ( !finite( p.position ) || !finite( p.normal ) || !std::isfinite( p.radius ) || p.radius <= 0 || p.radius > 256 )
					continue;
				const auto n = unit( p.normal ), u = unit( cross( std::abs( n.z ) > .8f ? Point{ 0, 1, 0 } : Point{ 0, 0, 1 }, n ) ), v = cross( n, u );
				const auto pt = [ & ]( float angle ) { return p.position + n * 1.5f + ( u * std::cos( angle ) + v * std::sin( angle ) ) * p.radius; };
				for ( int s = 0; s < 32; ++s ) {
					const float a = float( s ) * 6.28318530718f / 32, b = float( s + 1 ) * 6.28318530718f / 32;
					const auto mid = pt( ( a + b ) * .5f );
					bool covered   = false;
					for ( unsigned j = 0; j < patches.size( ) && !covered; ++j )
						if ( j != i ) {
							const auto& q      = patches[ j ];
							const auto qn      = unit( q.normal ), d = mid - q.position;
							const float h      = dot( d, qn );
							const float planar = dot( d, d ) - h * h;
							covered            = std::abs( h ) < 4.f && planar < q.radius * q.radius - .1f;
							if ( std::abs( planar - q.radius * q.radius ) < .1f && std::abs( h ) < 4 && j < i )
								covered = true;
						}
					if ( !covered )
						result.push_back( { pt( a ), pt( b ) } );
				}
			}
			return result;
		}

		constexpr int resolution = 32, lattice = 33;
		using Density            = std::array< std::uint8_t, resolution * resolution * resolution >;
		inline int cell( int x, int y, int z ) { return ( z * resolution + y ) * resolution + x; }
		inline int vertex( int x, int y, int z ) { return ( z * lattice + y ) * lattice + x; }
		struct SmokeMesh { std::vector< Segment > surface, footprint; unsigned occupied{ }; };

		SmokeMesh smoke_mesh( const Density& density, Point origin, float floor_z )
		{
			SmokeMesh out;
			if ( !finite( origin ) || !std::isfinite( floor_z ) )
				return out;
			std::vector< std::uint8_t > edges( lattice * lattice * lattice, 0 );
			std::array< bool, resolution * resolution > columns{ };
			const auto solid = [ & ]( int x, int y, int z ) {
				return x >= 0 && y >= 0 && z >= 0 && x < resolution && y < resolution && z < resolution && density[ cell( x, y, z ) ] != 0;
			};
			const auto mark = [ & ]( int x, int y, int z, int axis ) { edges[ vertex( x, y, z ) ] |= std::uint8_t( 1 << axis ); };
			const auto face = [ & ]( int x, int y, int z, int axis ) {
				const int u = ( axis + 1 ) % 3, v = ( axis + 2 ) % 3;
				int p[] = { x, y, z };
				mark( p[ 0 ], p[ 1 ], p[ 2 ], u );
				mark( p[ 0 ], p[ 1 ], p[ 2 ], v );
				++p[ v ];
				mark( p[ 0 ], p[ 1 ], p[ 2 ], u );
				--p[ v ];
				++p[ u ];
				mark( p[ 0 ], p[ 1 ], p[ 2 ], v );
			};
			for ( int z = 0; z < resolution; ++z )
				for ( int y = 0; y < resolution; ++y )
					for ( int x = 0; x < resolution; ++x )
						if ( solid( x, y, z ) ) {
							++out.occupied;
							columns[ y * resolution + x ] = true;
							for ( int axis = 0; axis < 3; ++axis )
								for ( int side : { -1, 1 } ) {
									int p[] = { x, y, z };
									p[ axis ] += side;
									if ( !solid( p[ 0 ], p[ 1 ], p[ 2 ] ) ) {
										p[ 0 ] = x;
										p[ 1 ] = y;
										p[ 2 ] = z;
										if ( side > 0 )
											++p[ axis ];
										face( p[ 0 ], p[ 1 ], p[ 2 ], axis );
									}
								}
						}
			const auto world = [ & ]( int x, int y, int z ) {
				return origin + Point{ ( float( x ) - 16.5f ) * 20, ( float( y ) - 16.5f ) * 20, ( float( z ) - 16.5f ) * 20 };
			};
			for ( int axis = 0; axis < 3; ++axis )
				for ( int v = 0; v < lattice; ++v )
					for ( int u = 0; u < lattice; ++u ) {
						int p[ 3 ]{ };
						p[ ( axis + 1 ) % 3 ] = u;
						p[ ( axis + 2 ) % 3 ] = v;
						int pos               = 0;
						while ( pos < resolution ) {
							p[ axis ] = pos;
							if ( !( edges[ vertex( p[ 0 ], p[ 1 ], p[ 2 ] ) ] & ( 1 << axis ) ) ) {
								++pos;
								continue;
							}
							const auto a = world( p[ 0 ], p[ 1 ], p[ 2 ] );
							do {
								p[ axis ] = ++pos;
							} while ( pos < resolution && ( edges[ vertex( p[ 0 ], p[ 1 ], p[ 2 ] ) ] & ( 1 << axis ) ) );
							out.surface.push_back( { a, world( p[ 0 ], p[ 1 ], p[ 2 ] ) } );
						}
					}
			const auto column = [ & ]( int x, int y ) { return x >= 0 && y >= 0 && x < resolution && y < resolution && columns[ y * resolution + x ]; };
			for ( int y = 0; y < resolution; ++y )
				for ( int x = 0; x < resolution; ++x )
					if ( column( x, y ) ) {
						const auto pos = [ & ]( int a, int b ) {
							auto p = world( a, b, 0 );
							p.z    = floor_z + 1.5f;
							return p;
						};
						if ( !column( x - 1, y ) )
							out.footprint.push_back( { pos( x, y ), pos( x, y + 1 ) } );
						if ( !column( x + 1, y ) )
							out.footprint.push_back( { pos( x + 1, y ), pos( x + 1, y + 1 ) } );
						if ( !column( x, y - 1 ) )
							out.footprint.push_back( { pos( x, y ), pos( x + 1, y ) } );
						if ( !column( x, y + 1 ) )
							out.footprint.push_back( { pos( x, y + 1 ), pos( x + 1, y + 1 ) } );
					}
			return out;
		}

		/* ---- Mori smoke_volume_contract.h: client build 14201 ( timestamp 0x6b04b843, the installed build 12-07 ) ---- */
		namespace smoke
		{
			constexpr std::uint32_t timestamp = 0x6b04b843, image_size = 0x2996000, codeview = 0x1f94fec;
			constexpr std::array< unsigned char, 24 > build_id{ 0x52, 0x53, 0x44, 0x53, 0xb8, 0x8b, 0x9b, 0x41, 0xe2, 0x78, 0x68, 0x48,
			                                                   0x8a, 0x21, 0x18, 0x1a, 0xbc, 0x98, 0x43, 0x49, 0x3f, 0, 0, 0 };
			constexpr std::uintptr_t blob_offset = 0x13b8, scene_list = 0x25b7ba0;
			struct Frame {
				std::uintptr_t texture{ }, scene{ };
				Point origin{ };
				std::uint32_t tick{ };
				std::uint16_t serial{ };
			};
			inline bool same( const Frame& a, const Frame& b )
			{
				return a.texture == b.texture && a.scene == b.scene && a.tick == b.tick && a.serial == b.serial && a.origin.x == b.origin.x &&
				       a.origin.y == b.origin.y && a.origin.z == b.origin.z;
			}
			bool header( std::uintptr_t entity, Frame& out )
			{
				Frame f;
				const auto b = entity + blob_offset;
				if ( !entity || !copy( b + 0xe0, &f.texture, sizeof( f.texture ) ) || !copy( b + 0xd8, &f.scene, sizeof( f.scene ) ) ||
				     !copy( b + 0xe8, &f.origin, sizeof( f.origin ) ) || !copy( b + 4, &f.tick, sizeof( f.tick ) ) ||
				     !copy( b + 0xd0, &f.serial, sizeof( f.serial ) ) || !f.texture || !f.scene || !finite( f.origin ) )
					return false;
				out = f;
				return true;
			}
			bool density( std::uintptr_t entity, const Frame& before, Density& out )
			{
				static std::vector< std::uint8_t > upload( 32 * 32 * 32 * 4 );
				if ( !copy( before.texture, upload.data( ), upload.size( ) ) )
					return false;
				Frame after;
				if ( !header( entity, after ) || !same( before, after ) )
					return false;
				// upload order is x-fastest; G = current frame, R = previous frame
				for ( std::size_t i = 0; i < out.size( ); ++i )
					out[ i ] = upload[ 4 * i + 1 ];
				return true;
			}
			bool covers_all( std::uintptr_t list, std::span< const std::uintptr_t > scenes )
			{
				if ( scenes.empty( ) || scenes.size( ) > 64 )
					return false;
				std::uintptr_t slots{ };
				std::uint16_t index{ };
				if ( !at( list + 8, slots ) || !slots || !at( list + 16, index ) || index == 0xffff )
					return false;
				std::array< std::uint16_t, 64 > visited{ };
				unsigned count = 0;
				while ( index != 0xffff ) {
					if ( count == visited.size( ) || index >= 4096 || std::find( visited.begin( ), visited.begin( ) + count, index ) != visited.begin( ) + count )
						return false;
					visited[ count++ ] = index;
					std::uintptr_t scene{ };
					std::uint16_t next{ };
					if ( !at( slots + index * 16, scene ) || !at( slots + index * 16 + 10, next ) || std::find( scenes.begin( ), scenes.end( ), scene ) == scenes.end( ) )
						return false;
					index = next;
				}
				std::uintptr_t after{ };
				std::uint16_t head{ };
				return count == scenes.size( ) && at( list + 8, after ) && after == slots && at( list + 16, head ) && head == visited[ 0 ];
			}
		}
	}

	/* ---- Mori grenade_areas.inc ---- */
	namespace grenade_areas
	{
		bool supported( )
		{
			static const bool result = [ ] {
				const auto base = reinterpret_cast< std::uintptr_t >( GetModuleHandleW( L"client.dll" ) );
				IMAGE_DOS_HEADER dos{ };
				IMAGE_NT_HEADERS64 nt{ };
				std::array< unsigned char, 24 > id{ };
				bool ok = base && at( base, dos ) && dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew >= 0 && dos.e_lfanew <= 4096 &&
				          at( base + dos.e_lfanew, nt ) && nt.Signature == IMAGE_NT_SIGNATURE && nt.FileHeader.TimeDateStamp == area::smoke::timestamp &&
				          nt.OptionalHeader.SizeOfImage == area::smoke::image_size && copy( base + area::smoke::codeview, id.data( ), id.size( ) ) &&
				          id == area::smoke::build_id;
				// tail data is only trusted on the exact image + schema anchors; anything else keeps normal smoke
				ok = ok && SchemaManager::GetOffset( "C_SmokeGrenadeProjectile", "m_VoxelFrameData" ) == 0x1388 &&
				     SchemaManager::GetOffset( "C_SmokeGrenadeProjectile", "m_bSmokeEffectSpawned" ) == 0x13aa;
				if ( ok ) {
					MESSAGE_INFO( "[vp_grenade] smoke voxel contract ok ( build 0x%x )", area::smoke::timestamp );
				} else {
					MESSAGE_ERROR( "[vp_grenade] smoke voxel contract mismatch: smoke radius / wireframe off ( client.dll not build 0x%x )", area::smoke::timestamp );
				}
				return ok;
			}( );
			return result;
		}

		struct SmokePublication {
			ULONGLONG time{ };
			std::vector< std::uintptr_t > scenes;
		};
		std::atomic< std::shared_ptr< const SmokePublication > > publication;

		struct Cached {
			void* entity{ };
			bool touched{ };
			ULONGLONG checked{ }, poll{ };
			area::smoke::Frame frame{ };
			area::Point detonation{ };
			area::SmokeMesh mesh;
			std::vector< area::Patch > patches;
			std::vector< area::Segment > fire;
		};
		std::unordered_map< int, Cached > cache;
		std::size_t smoke_cursor{ };

		void invalidate( ) { publication.store( nullptr, std::memory_order_release ); }
		void clear( )
		{
			invalidate( );
			cache.clear( );
			smoke_cursor = 0;
		}

		bool replace_smoke( )
		{
			const auto p = publication.load( std::memory_order_acquire );
			if ( !p || GetTickCount64( ) - p->time > 150 || p->scenes.empty( ) || !supported( ) )
				return false;
			const auto list = reinterpret_cast< std::uintptr_t >( GetModuleHandleW( L"client.dll" ) ) + area::smoke::scene_list;
			return area::smoke::covers_all( list, p->scenes );
		}

		void sample_smoke( Cached& c, ULONGLONG now )
		{
			c.poll = now;
			area::smoke::Frame frame{ };
			const auto entity = reinterpret_cast< std::uintptr_t >( c.entity );
			if ( !supported( ) || !area::smoke::header( entity, frame ) )
				return;
			area::Point detonation{ };
			if ( !field( c.entity, "C_SmokeGrenadeProjectile", "m_vSmokeDetonationPos", detonation ) || !area::finite( detonation ) )
				return;
			if ( area::smoke::same( c.frame, frame ) && !c.mesh.surface.empty( ) ) {
				c.checked = now;
				return;
			}
			static area::Density density{ };
			if ( !area::smoke::density( entity, frame, density ) )
				return;
			auto mesh    = area::smoke_mesh( density, frame.origin, detonation.z );
			c.frame      = frame;
			c.detonation = detonation;
			c.mesh       = std::move( mesh );
			c.checked    = now;
		}

		void sample_fire( Cached& c, ULONGLONG now )
		{
			c.poll = now;
			int count   = 0;
			float width = 0.f;
			std::array< area::Point, 64 > positions{ }, normals{ };
			std::array< bool, 64 > burning{ };
			if ( !field( c.entity, "C_Inferno", "m_fireCount", count ) || count < 0 || count > 64 || !field( c.entity, "C_Inferno", "m_maxFireHalfWidth", width ) ||
			     !std::isfinite( width ) || width <= 0 || width > 256 || !field( c.entity, "C_Inferno", "m_firePositions", positions ) ||
			     !field( c.entity, "C_Inferno", "m_BurnNormal", normals ) || !field( c.entity, "C_Inferno", "m_bFireIsBurning", burning ) ) {
				c.checked = 0;
				return;
			}
			std::vector< area::Patch > patches;
			patches.reserve( count );
			for ( int i = 0; i < count; ++i )
				if ( burning[ i ] && area::finite( positions[ i ] ) && area::finite( normals[ i ] ) )
					patches.push_back( { positions[ i ], normals[ i ], width } );
			const bool changed = patches.size( ) != c.patches.size( ) ||
			                     ( !patches.empty( ) && std::memcmp( patches.data( ), c.patches.data( ), patches.size( ) * sizeof( area::Patch ) ) != 0 );
			if ( changed ) {
				c.fire    = area::fire_outline( patches );
				c.patches = std::move( patches );
			}
			c.checked = now;
		}

		/* Mori lines(): near plane clip at w = .1 */
		void lines( std::vector< n_esp::esp_draw_cmd_t >& out, std::span< const area::Segment > segments, ImU32 color )
		{
			const float* const m = view_matrix( );
			if ( !m )
				return;
			float sw = 0.f, sh = 0.f;
			view_screen_size( sw, sh );
			const bool mirror = view_is_mirroring( );
			for ( const auto& s : segments ) {
				auto a = s.a, b = s.b;
				const auto w = [ & ]( area::Point p ) { return p.x * m[ 12 ] + p.y * m[ 13 ] + p.z * m[ 14 ] + m[ 15 ]; };
				float wa = w( a ), wb = w( b );
				if ( !std::isfinite( wa ) || !std::isfinite( wb ) || ( wa < .1f && wb < .1f ) )
					continue;
				if ( wa < .1f ) {
					a  = a + ( b - a ) * ( ( .1f - wa ) / ( wb - wa ) );
					wa = .1f;
				}
				if ( wb < .1f ) {
					b  = b + ( a - b ) * ( ( .1f - wb ) / ( wa - wb ) );
					wb = .1f;
				}
				const auto project = [ & ]( area::Point p, float depth ) {
					float x = sw * .5f * ( 1 + ( p.x * m[ 0 ] + p.y * m[ 1 ] + p.z * m[ 2 ] + m[ 3 ] ) / depth );
					if ( mirror )
						x = sw - x;
					return ImVec2{ view_overlay_x( x ), sh * .5f * ( 1 - ( p.x * m[ 4 ] + p.y * m[ 5 ] + p.z * m[ 6 ] + m[ 7 ] ) / depth ) };
				};
				const auto p = project( a, wa ), q = project( b, wb );
				if ( std::isfinite( p.x ) && std::isfinite( p.y ) && std::isfinite( q.x ) && std::isfinite( q.y ) )
					n_esp::push_line( out, p, q, color, 1.25f );
			}
		}

		void render( std::vector< n_esp::esp_draw_cmd_t >& out, const std::vector< Cache::Entities >& entities )
		{
			const bool smoke_radius   = GET_VARIABLE( g_variables.m_grenade_smoke_radius, bool );
			const bool smoke_wire     = GET_VARIABLE( g_variables.m_grenade_smoke_wireframe, bool );
			const bool molotov_radius = GET_VARIABLE( g_variables.m_grenade_molotov_radius, bool );
			if ( !smoke_radius && !molotov_radius ) {
				if ( !cache.empty( ) )
					clear( );
				else
					invalidate( );
				return;
			}
			const auto now = GetTickCount64( );
			for ( auto& [ handle, c ] : cache )
				c.touched = false;
			std::array< Cached*, 64 > smokes{ };
			unsigned smoke_count = 0;
			for ( const auto& e : entities ) {
				const char* const cls = class_name( e.pBaseEntity );
				if ( !cls )
					continue;
				const bool is_smoke = !std::strcmp( cls, "C_SmokeGrenadeProjectile" );
				if ( ( is_smoke && !smoke_radius ) || ( !is_smoke && ( !molotov_radius || std::strcmp( cls, "C_Inferno" ) != 0 ) ) )
					continue;
				if ( is_smoke && smoke_count == smokes.size( ) )
					continue;
				auto& c = cache[ e.EntityIndex ];
				if ( c.entity != e.pBaseEntity ) {
					c        = { };
					c.entity = e.pBaseEntity;
				}
				c.touched = true;
				if ( is_smoke )
					smokes[ smoke_count++ ] = &c;
				else {
					if ( now - c.poll >= 50 )
						sample_fire( c, now );
					if ( c.checked && now - c.checked < 150 )
						lines( out, c.fire, IM_COL32( 255, 164, 80, 235 ) );
				}
			}
			// at most two voxel grids rebuilt per frame, each at most 20 Hz
			unsigned sampled = 0;
			for ( unsigned i = 0; i < smoke_count && sampled < 2; ++i ) {
				auto& c = *smokes[ ( smoke_cursor + i ) % smoke_count ];
				if ( now - c.poll >= 50 ) {
					sample_smoke( c, now );
					++sampled;
				}
			}
			if ( smoke_count )
				smoke_cursor = ( smoke_cursor + 1 ) % smoke_count;
			auto next        = std::make_shared< SmokePublication >( );
			next->time       = now;
			std::size_t total = 0;
			bool complete    = smoke_count > 0;
			for ( unsigned i = 0; i < smoke_count; ++i ) {
				const auto& c = *smokes[ i ];
				if ( !c.checked || now - c.checked >= 150 || c.mesh.surface.empty( ) ) {
					complete = false;
					continue;
				}
				if ( smoke_wire ) {
					total += c.mesh.surface.size( );
					if ( total > 12000 ) {
						complete = false;
						continue;
					}
					lines( out, c.mesh.surface, IM_COL32( 210, 225, 240, 165 ) );
					next->scenes.push_back( c.frame.scene );
					next->time = ( std::min )( next->time, c.checked );
				} else
					lines( out, c.mesh.footprint, IM_COL32( 210, 225, 240, 235 ) );
			}
			if ( smoke_wire && complete )
				publication.store( std::move( next ), std::memory_order_release );
			else
				invalidate( );
			std::erase_if( cache, [ ]( const auto& pair ) { return !pair.second.touched; } );

			static bool logged = false;
			if ( !logged && smoke_count && smoke_radius ) {
				logged = true;
				MESSAGE_INFO( "[vp_grenade] smoke radius first frame: %u smokes, contract %s", smoke_count, supported( ) ? "ok" : "off" );
			}
		}
	}

	/* ---- velocity projectile.overlay: drawing helpers ---- */
	void push_convex( std::vector< n_esp::esp_draw_cmd_t >& out, const ImVec2& hub, const ImVec2* pts, const std::size_t n, const bool closed, const ImU32 col )
	{
		if ( n < 2 || !( col & IM_COL32_A_MASK ) )
			return;
		const std::size_t last = closed ? n : n - 1;
		for ( std::size_t i = 0; i < last; ++i ) {
			n_esp::esp_draw_cmd_t c;
			c.type = n_esp::e_cmd_type::poly_filled;
			c.p1   = hub;
			c.p2   = pts[ i ];
			c.p3   = pts[ ( i + 1 ) % n ];
			c.p4   = pts[ ( i + 1 ) % n ];
			c.col1 = col;
			out.push_back( c );
		}
	}

	void push_polyline( std::vector< n_esp::esp_draw_cmd_t >& out, const ImVec2* pts, const std::size_t n, const bool closed, const ImU32 col, const float thickness )
	{
		if ( n < 2 || !( col & IM_COL32_A_MASK ) )
			return;
		for ( std::size_t i = 0; i + 1 < n; ++i )
			n_esp::push_line( out, pts[ i ], pts[ i + 1 ], col, thickness );
		if ( closed )
			n_esp::push_line( out, pts[ n - 1 ], pts[ 0 ], col, thickness );
	}

	ImU32 scale_alpha( const c_color& c, const float k )
	{
		const ImU32 v = c.get_u32( );
		const float a = static_cast< float >( ( v >> IM_COL32_A_SHIFT ) & 0xFF ) * std::clamp( k, 0.f, 1.f );
		return ( v & ~IM_COL32_A_MASK ) | ( static_cast< ImU32 >( a ) << IM_COL32_A_SHIFT );
	}
	ImU32 scale_alpha( const ImU32 v, const float k )
	{
		const float a = static_cast< float >( ( v >> IM_COL32_A_SHIFT ) & 0xFF ) * std::clamp( k, 0.f, 1.f );
		return ( v & ~IM_COL32_A_MASK ) | ( static_cast< ImU32 >( a ) << IM_COL32_A_SHIFT );
	}

	constexpr float k_edge_padding        = 52.f;
	constexpr float k_icon_radius         = 18.f;
	constexpr float k_arc_radius          = 22.f;
	constexpr float k_arc_thickness       = 2.75f;
	constexpr int k_segments              = 32;
	constexpr float k_arrow_length        = 11.f;
	constexpr float k_arrow_spread        = 0.45f;
	constexpr int k_arrow_arc_segments    = 10;
	constexpr float k_arrow_gap           = 3.5f;
	constexpr float k_arrow_base_r        = k_arc_radius + k_arrow_gap;
	constexpr float k_arrow_tip_r         = k_arrow_base_r + k_arrow_length;
	constexpr float k_fade_speed          = 3.f;
	constexpr float k_anchor_world_offset = 80.f;

	/* velocity edge clamp: ray from screen centre to the edge padding box */
	bool edge_anchor( const ImVec2& screen, const float w, float& cx, float& cy, float& dir_angle )
	{
		float sw = 0.f, sh = 0.f;
		view_screen_size( sw, sh );
		const float center_x = sw * 0.5f, center_y = sh * 0.5f;
		float dx = view_screen_x( screen.x ) - center_x, dy = screen.y - center_y;
		if ( w <= 0.f ) {
			dx = -dx;
			dy = -dy;
		}
		const float len = std::sqrt( dx * dx + dy * dy );
		if ( len < 1.f )
			return false;
		dx /= len;
		dy /= len;
		float t_min = FLT_MAX;
		if ( std::fabs( dx ) > 0.001f ) {
			const float t_left = ( k_edge_padding - center_x ) / dx, t_right = ( sw - k_edge_padding - center_x ) / dx;
			if ( t_left > 0.f )
				t_min = ( std::min )( t_min, t_left );
			if ( t_right > 0.f )
				t_min = ( std::min )( t_min, t_right );
		}
		if ( std::fabs( dy ) > 0.001f ) {
			const float t_top = ( k_edge_padding - center_y ) / dy, t_bottom = ( sh - k_edge_padding - center_y ) / dy;
			if ( t_top > 0.f )
				t_min = ( std::min )( t_min, t_top );
			if ( t_bottom > 0.f )
				t_min = ( std::min )( t_min, t_bottom );
		}
		const float edge_x = std::clamp( center_x + dx * t_min, k_edge_padding, ( std::max )( k_edge_padding, sw - k_edge_padding ) );
		const float edge_y = std::clamp( center_y + dy * t_min, k_edge_padding, ( std::max )( k_edge_padding, sh - k_edge_padding ) );
		dir_angle          = std::atan2( dy, dx );
		cx                 = view_overlay_x( edge_x - std::cos( dir_angle ) * k_arrow_tip_r );
		cy                 = edge_y - std::sin( dir_angle ) * k_arrow_tip_r;
		dir_angle          = std::atan2( dy, view_overlay_x( center_x + dx ) - center_x );
		return true;
	}

	/* ---- velocity projectile.overlay add_inferno: drawable layout RE'd on build 0x6b04b843 ----
	   C_Inferno drawables [ 64 ] x 0x1b0 end at m_drawableCount ( add drawable @ client 0x180d4f470: imul 0x1b0, base 0x1a60, inc [ 0x8660 ] );
	   +0x0 position, +0x38 float [ 15 ] trace fractions, +0x1a8 current radius ( starts 0 ), +0x1ac target radius ( draw @ 0x180d46cec ) */
	constexpr std::uint32_t k_drawable_size = 0x1b0;
	constexpr int k_directions              = 15;

	std::uint32_t drawables_offset( )
	{
		static const std::uint32_t off = [ ] {
			const std::uint32_t count = SchemaManager::GetOffset( "C_Inferno", "m_drawableCount" );
			const std::uint32_t tick  = SchemaManager::GetOffset( "C_Inferno", "m_nFireEffectTickBegin" );
			const std::uint32_t base  = count > 64 * k_drawable_size ? count - 64 * k_drawable_size : 0;
			// layout guard: the array starts right after m_nFireEffectTickBegin ( 0x1a5c + 4 = 0x1a60 on 12-07 )
			if ( !count || !tick || base != tick + 4 ) {
				MESSAGE_ERROR( "[vp_grenade] inferno drawable layout changed ( count 0x%x tick 0x%x ): inferno overlay off", count, tick );
				return 0u;
			}
			MESSAGE_INFO( "[vp_grenade] inferno drawables at 0x%x count 0x%x", base, count );
			return base;
		}( );
		return off;
	}

	struct inferno_state_t {
		std::array< float, 64 * k_directions > radii{ };
		std::vector< Vector3D > last_world_points;
		float fade_alpha = 0.f;
		bool was_active  = false;
		bool touched     = false;
		clock_t_::time_point spawn_time{ };
		Vector3D last_avg_pos{ };
	};
	std::unordered_map< C_BaseEntity*, inferno_state_t > g_infernos;
	clock_t_::time_point g_last_frame{ };

	float cross2( const ImVec2& o, const ImVec2& a, const ImVec2& b ) { return ( a.x - o.x ) * ( b.y - o.y ) - ( a.y - o.y ) * ( b.x - o.x ); }

	n_vp_grenade::indicator_style_t inferno_indicator_style( )
	{
		n_vp_grenade::indicator_style_t s;
		s.arc           = GET_VARIABLE( g_variables.m_grenade_indicator_inferno_arc_color, c_color ).get_u32( );
		s.icon          = GET_VARIABLE( g_variables.m_grenade_indicator_inferno_icon_color, c_color ).get_u32( );
		s.background    = GET_VARIABLE( g_variables.m_grenade_indicator_inferno_background_color, c_color ).get_u32( );
		s.glow          = GET_VARIABLE( g_variables.m_grenade_indicator_inferno_glow, bool );
		s.glow_strength = GET_VARIABLE( g_variables.m_grenade_indicator_inferno_glow_strength, float );
		return s;
	}

	void add_inferno( std::vector< n_esp::esp_draw_cmd_t >& out, C_BaseEntity* entity, const float dt, const bool hull, const bool indicator )
	{
		const std::uint32_t drawables = drawables_offset( );
		const std::uint32_t count_off = SchemaManager::GetOffset( "C_Inferno", "m_drawableCount" );
		const std::uint32_t burn_off  = SchemaManager::GetOffset( "C_Inferno", "m_bFireIsBurning" );
		if ( !drawables || !count_off || !burn_off )
			return;
		const auto base = reinterpret_cast< std::uintptr_t >( entity );
		int drawable_count = 0;
		if ( !at( base + count_off, drawable_count ) )
			return;

		auto& state = g_infernos[ entity ];
		state.touched = true;
		const int count    = std::clamp( drawable_count, 0, 64 );
		const float lerp_t = ( std::min )( 6.f * dt, 1.f );

		std::vector< Vector3D > world_points;
		Vector3D avg_pos{ };
		int active_count = 0;
		bool any_active  = false;
		for ( int i = 0; i < count; ++i ) {
			bool burning = false;
			if ( !at( base + burn_off + i, burning ) || !burning )
				continue;
			const std::uintptr_t d = base + drawables + static_cast< std::uintptr_t >( i ) * k_drawable_size;
			Vector3D position{ };
			float current_radius = 0.f, target_radius = 0.f;
			std::array< float, k_directions > fracs{ };
			if ( !at( d, position ) || !at( d + 0x1a8, current_radius ) || !at( d + 0x1ac, target_radius ) || !at( d + 0x38, fracs ) )
				continue;
			if ( current_radius < 1.f )
				continue;
			any_active = true;
			avg_pos    = avg_pos + position;
			++active_count;
			const float extent = ( std::max )( 60.f, current_radius );
			for ( int dir = 0; dir < k_directions; ++dir ) {
				const int idx     = i * k_directions + dir;
				const float angle = k_pi2 * static_cast< float >( dir ) / static_cast< float >( k_directions );
				const float target = ( std::min )( fracs[ dir ] * target_radius, extent );
				state.radii[ idx ] += ( target - state.radii[ idx ] ) * lerp_t;
				world_points.push_back( position + Vector3D( std::cos( angle ) * state.radii[ idx ], std::sin( angle ) * state.radii[ idx ], 0.f ) );
			}
		}

		if ( any_active ) {
			state.fade_alpha        = ( std::min )( state.fade_alpha + k_fade_speed * dt, 1.f );
			state.was_active        = true;
			state.last_world_points = world_points;
			if ( state.spawn_time == clock_t_::time_point{ } )
				state.spawn_time = clock_t_::now( );
		} else if ( state.was_active ) {
			state.fade_alpha -= k_fade_speed * dt;
			if ( state.fade_alpha <= 0.f ) {
				g_infernos.erase( entity );
				return;
			}
			world_points = state.last_world_points;
		} else
			return;

		if ( hull ) {
			std::vector< ImVec2 > points;
			points.reserve( world_points.size( ) );
			for ( const Vector3D& wp : world_points ) {
				ImVec2 s{ };
				float w        = 0.f;
				bool on_screen = false;
				if ( n_vp_grenade::project_full( wp, s, w, on_screen ) && w > 0.001f )
					points.push_back( s );
			}
			if ( points.size( ) >= 3 ) {
				std::sort( points.begin( ), points.end( ), [ ]( const ImVec2& a, const ImVec2& b ) { return a.x < b.x || ( a.x == b.x && a.y < b.y ); } );
				std::vector< ImVec2 > lower, upper;
				for ( const auto& p : points ) {
					while ( lower.size( ) >= 2 && cross2( lower[ lower.size( ) - 2 ], lower.back( ), p ) <= 0.f )
						lower.pop_back( );
					lower.push_back( p );
				}
				for ( auto it = points.rbegin( ); it != points.rend( ); ++it ) {
					while ( upper.size( ) >= 2 && cross2( upper[ upper.size( ) - 2 ], upper.back( ), *it ) <= 0.f )
						upper.pop_back( );
					upper.push_back( *it );
				}
				lower.pop_back( );
				upper.pop_back( );
				lower.insert( lower.end( ), upper.begin( ), upper.end( ) );
				if ( lower.size( ) >= 3 ) {
					float hx = 0.f, hy = 0.f;
					for ( const auto& p : lower ) {
						hx += p.x;
						hy += p.y;
					}
					hx /= static_cast< float >( lower.size( ) );
					hy /= static_cast< float >( lower.size( ) );
					const float alpha_scale = state.fade_alpha;
					const c_color& outline  = GET_VARIABLE( g_variables.m_inferno_overlay_outline_color, c_color );
					const float thickness   = GET_VARIABLE( g_variables.m_inferno_overlay_thickness, float );
					/* velocity draws fill + wide outline on its blurred glow layer: here = plain layers under the outline */
					if ( GET_VARIABLE( g_variables.m_inferno_overlay_glow, bool ) ) {
						const float strength = GET_VARIABLE( g_variables.m_inferno_overlay_glow_strength, float );
						const ImU32 fill     = scale_alpha( GET_VARIABLE( g_variables.m_inferno_overlay_fill_color, c_color ), strength * alpha_scale );
						constexpr int ring_count = 8;
						std::vector< ImVec2 > shrunk( lower.size( ) );
						for ( int r = 0; r < ring_count; ++r ) {
							const float t   = static_cast< float >( r ) / static_cast< float >( ring_count );
							const ImU32 col = scale_alpha( fill, 1.f - t );
							if ( !( col & IM_COL32_A_MASK ) )
								continue;
							for ( std::size_t i = 0; i < lower.size( ); ++i )
								shrunk[ i ] = ImVec2( lower[ i ].x + ( hx - lower[ i ].x ) * t, lower[ i ].y + ( hy - lower[ i ].y ) * t );
							push_convex( out, ImVec2( hx, hy ), shrunk.data( ), shrunk.size( ), true, col );
						}
						push_polyline( out, lower.data( ), lower.size( ), true, scale_alpha( outline, strength * alpha_scale ), thickness + 2.f );
					}
					push_polyline( out, lower.data( ), lower.size( ), true, scale_alpha( outline, alpha_scale ), thickness );
				}
			}
		}

		if ( !indicator )
			return;
		if ( active_count > 0 )
			state.last_avg_pos = avg_pos * ( 1.f / static_cast< float >( active_count ) );
		if ( state.last_avg_pos.x == 0.f && state.last_avg_pos.y == 0.f && state.last_avg_pos.z == 0.f )
			return;

		float fire_lifetime = 7.f;
		field( entity, "C_Inferno", "m_nFireLifetime", fire_lifetime );
		const float elapsed   = seconds_since( state.spawn_time );
		const float remaining = ( std::max )( 0.f, fire_lifetime - elapsed );
		const float frac      = fire_lifetime > 0.f ? std::clamp( remaining / fire_lifetime, 0.f, 1.f ) : 0.f;

		ImVec2 target{ }, anchor{ };
		float target_w = 0.f, anchor_w = 0.f;
		bool target_on = false, anchor_on = false;
		if ( !n_vp_grenade::project_full( state.last_avg_pos, target, target_w, target_on ) ||
		     !n_vp_grenade::project_full( state.last_avg_pos + Vector3D( 0.f, 0.f, k_anchor_world_offset ), anchor, anchor_w, anchor_on ) )
			return;
		const auto style = inferno_indicator_style( );
		if ( anchor_on && target_w > 0.f ) {
			const float dx    = target.x - anchor.x, dy = target.y - anchor.y;
			const float len   = std::sqrt( dx * dx + dy * dy );
			const float angle = len > 0.1f ? std::atan2( dy, dx ) : k_pi * 0.5f;
			n_vp_grenade::push_indicator( out, anchor.x, anchor.y, angle, true, frac, state.fade_alpha, true, style );
			return;
		}
		float cx = 0.f, cy = 0.f, angle = 0.f;
		if ( edge_anchor( target, target_w, cx, cy, angle ) )
			n_vp_grenade::push_indicator( out, cx, cy, angle, true, frac, state.fade_alpha, true, style );
	}

	/* ---- velocity projectile.trajectory straight throw ( angle correction only ) ---- */
	constexpr std::uint32_t k_release_cmds = 8;

	struct throw_latch_t {
		std::uint32_t cmd = 0;
		bool window       = false;
		float strength    = 1.f;
		float speed       = 0.f;
	} g_throw{ };
	std::uint32_t g_release_cmd = 0;
	bool g_throw_logged         = false;

	float throw_velocity( void* weapon )
	{
		static const std::uint32_t subclass = SchemaManager::GetOffset( "C_BaseEntity", "m_nSubclassID" );
		if ( !weapon || !subclass )
			return 0.f;
		void* vdata = nullptr;
		if ( !at( reinterpret_cast< std::uintptr_t >( weapon ) + subclass + 8, vdata ) || !vdata )
			return 0.f;
		float v = 0.f;
		return field( vdata, "CCSWeaponBaseVData", "m_flThrowVelocity", v ) ? v : 0.f;
	}

	void write_view( CUserCmd* cmd, const float pitch, const float yaw )
	{
		if ( Vector3D* base = cmd->GetViewAngles( ) ) {
			base->x = pitch;
			base->y = yaw;
		}
		if ( !cmd->CSGOUserCmd.InputHistoryEntry.pRep )
			return;
		for ( int i = 0; i < cmd->CSGOUserCmd.InputHistoryEntry.nCurrentSize; ++i ) {
			if ( auto* hist = cmd->CSGOUserCmd.InputHistoryEntry.pRep->tElements[ i ]; hist && hist->ViewAngles ) {
				hist->ViewAngles->Angle.x = pitch;
				hist->ViewAngles->Angle.y = yaw;
				hist->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
			}
		}
	}
}

bool n_vp_grenade::project_full( const Vector3D& p, ImVec2& screen, float& w, bool& on_screen )
{
	const float* const m = view_matrix( );
	if ( !m )
		return false;
	float sw = 0.f, sh = 0.f;
	view_screen_size( sw, sh );
	w = m[ 12 ] * p.x + m[ 13 ] * p.y + m[ 14 ] * p.z + m[ 15 ];
	if ( std::fabs( w ) < 1e-6f || !std::isfinite( w ) )
		return false;
	const float x = ( m[ 0 ] * p.x + m[ 1 ] * p.y + m[ 2 ] * p.z + m[ 3 ] ) / w;
	const float y = ( m[ 4 ] * p.x + m[ 5 ] * p.y + m[ 6 ] * p.z + m[ 7 ] ) / w;
	screen        = ImVec2( sw * 0.5f + x * sw * 0.5f, sh * 0.5f - y * sh * 0.5f );
	if ( view_is_mirroring( ) )
		screen.x = sw - screen.x;
	on_screen = w > 0.001f && screen.x >= 0.f && screen.x <= sw && screen.y >= 0.f && screen.y <= sh;
	screen.x  = view_overlay_x( screen.x );
	return std::isfinite( screen.x ) && std::isfinite( screen.y );
}

void n_vp_grenade::push_indicator( std::vector< n_esp::esp_draw_cmd_t >& out, const float cx, const float cy, const float dir_angle, const bool has_arrow,
                                   const float timer_frac, const float alpha, const bool is_fire, const indicator_style_t& style )
{
	if ( alpha <= 0.f )
		return;
	constexpr float half_pi = k_pi * 0.5f;

	n_esp::esp_draw_cmd_t bg;
	bg.type   = n_esp::e_cmd_type::circle_filled;
	bg.p1     = ImVec2( cx, cy );
	bg.radius = k_icon_radius;
	bg.col1   = scale_alpha( style.background, alpha );
	out.push_back( bg );

	/* velocity: svg fire / hegrenade icon; botox icon font glyphs ( esp thrown projectiles ) */
	const char* const icon = reinterpret_cast< const char* >( is_fire ? u8"" : u8"" );
	const ImVec2 isize     = n_esp::measure_text( n_esp::esp_font_icon, icon );
	n_esp::push_text( out, n_esp::esp_font_icon, ImVec2( std::floor( cx - isize.x * 0.5f ), std::floor( cy - isize.y * 0.5f ) ), icon, scale_alpha( style.icon, alpha ),
	                  0, 0 );

	const float arc_end = timer_frac * k_pi2;
	if ( arc_end > 0.01f ) {
		const int arc_segs = ( std::max )( 3, static_cast< int >( k_segments * timer_frac ) );
		std::vector< ImVec2 > arc( static_cast< std::size_t >( arc_segs ) + 1 );
		for ( int i = 0; i <= arc_segs; ++i ) {
			const float a = -half_pi + static_cast< float >( i ) / static_cast< float >( arc_segs ) * arc_end;
			arc[ i ]      = ImVec2( cx + std::cos( a ) * k_arc_radius, cy + std::sin( a ) * k_arc_radius );
		}
		if ( style.glow )
			push_polyline( out, arc.data( ), arc.size( ), false, scale_alpha( style.arc, style.glow_strength * alpha ), k_arc_thickness + 2.f );
		push_polyline( out, arc.data( ), arc.size( ), false, scale_alpha( style.arc, alpha ), k_arc_thickness );
	}

	if ( !has_arrow )
		return;
	const ImVec2 tip( cx + std::cos( dir_angle ) * k_arrow_tip_r, cy + std::sin( dir_angle ) * k_arrow_tip_r );
	const float left = dir_angle - k_arrow_spread, right = dir_angle + k_arrow_spread;
	std::vector< ImVec2 > base;
	base.push_back( ImVec2( cx + std::cos( right ) * k_arrow_base_r, cy + std::sin( right ) * k_arrow_base_r ) );
	for ( int i = k_arrow_arc_segments - 1; i >= 1; --i ) {
		const float t = static_cast< float >( i ) / static_cast< float >( k_arrow_arc_segments );
		const float a = left + t * ( right - left );
		base.push_back( ImVec2( cx + std::cos( a ) * k_arrow_base_r, cy + std::sin( a ) * k_arrow_base_r ) );
	}
	base.push_back( ImVec2( cx + std::cos( left ) * k_arrow_base_r, cy + std::sin( left ) * k_arrow_base_r ) );
	if ( style.glow )
		push_convex( out, tip, base.data( ), base.size( ), false, scale_alpha( style.arc, style.glow_strength * alpha ) );
	push_convex( out, tip, base.data( ), base.size( ), false, scale_alpha( style.arc, alpha ) );
}

void n_vp_grenade::push_landing_indicator( std::vector< n_esp::esp_draw_cmd_t >& out, const Vector3D& world, const float timer_frac, const bool is_fire,
                                           const indicator_style_t& style )
{
	ImVec2 s{ };
	float w        = 0.f;
	bool on_screen = false;
	if ( !project_full( world, s, w, on_screen ) )
		return;
	static bool logged = false;
	if ( !logged ) {
		logged = true;
		MESSAGE_INFO( "[vp_grenade] first landing indicator fire=%d frac=%.2f on_screen=%d", is_fire, timer_frac, on_screen );
	}
	if ( on_screen ) {
		push_indicator( out, s.x, s.y, 0.f, false, timer_frac, 1.f, is_fire, style );
		return;
	}
	float cx = 0.f, cy = 0.f, angle = 0.f;
	if ( edge_anchor( s, w, cx, cy, angle ) )
		push_indicator( out, cx, cy, angle, true, timer_frac, 1.f, is_fire, style );
}

void n_vp_grenade::collect( std::vector< n_esp::esp_draw_cmd_t >& out )
{
	const auto now = clock_t_::now( );
	const float dt = g_last_frame == clock_t_::time_point{ } ? 0.f : std::clamp( std::chrono::duration< float >( now - g_last_frame ).count( ), 0.f, 0.25f );
	g_last_frame   = now;

	const bool hull      = GET_VARIABLE( g_variables.m_inferno_overlay, bool );
	const bool indicator = GET_VARIABLE( g_variables.m_grenade_indicators, bool ) && GET_VARIABLE( g_variables.m_grenade_indicator_inferno, bool );
	const bool areas     = GET_VARIABLE( g_variables.m_grenade_smoke_radius, bool ) || GET_VARIABLE( g_variables.m_grenade_molotov_radius, bool );

	const auto entities = areas || hull || indicator ? Cache::GetEntitiesFromCache( ) : std::vector< Cache::Entities >{ };
	grenade_areas::render( out, entities );

	if ( !hull && !indicator ) {
		g_infernos.clear( );
		return;
	}
	for ( auto& [ e, s ] : g_infernos )
		s.touched = false;
	for ( const auto& entry : entities ) {
		const char* const cls = class_name( entry.pBaseEntity );
		if ( cls && !std::strcmp( cls, "C_Inferno" ) )
			add_inferno( out, entry.pBaseEntity, dt, hull, indicator );
	}
	std::erase_if( g_infernos, [ ]( const auto& kv ) { return !kv.second.touched; } );
}

void n_vp_grenade::reset( )
{
	grenade_areas::clear( );
	g_infernos.clear( );
	g_last_frame = { };
}

bool n_vp_grenade::replace_smoke( )
{
	return GET_VARIABLE( g_variables.m_grenade_smoke_radius, bool ) && GET_VARIABLE( g_variables.m_grenade_smoke_wireframe, bool ) && grenade_areas::replace_smoke( );
}

bool n_vp_grenade::thrown_allowed( const char* cls, const Vector3D& pos )
{
	if ( !cls )
		return true;
	int group = -1;
	if ( std::strstr( cls, "HEGrenade" ) )
		group = 0;
	else if ( std::strstr( cls, "Flashbang" ) )
		group = 1;
	else if ( std::strstr( cls, "Smoke" ) )
		group = 2;
	else if ( std::strstr( cls, "Molotov" ) || std::strstr( cls, "Incendiary" ) )
		group = 3;
	else if ( std::strstr( cls, "Decoy" ) )
		group = 4;
	const auto& types = GET_VARIABLE( g_variables.m_thrown_objects_types, std::vector< bool > );
	if ( group >= 0 && group < static_cast< int >( types.size( ) ) && !types[ group ] )
		return false;
	C_CSPlayerPawn* const local = C_CSPlayerPawn::GetLocalPlayer( );
	if ( !local )
		return true;
	const float limit = GET_VARIABLE( g_variables.m_thrown_objects_max_distance, float );
	return limit <= 0.f || ( local->GetEyePosition( ) - pos ).Length( ) * 0.01905f <= limit;
}

void n_vp_grenade::on_create_move_pre( CUserCmd* cmd )
{
	void* const weapon = Globals::ActiveWeapon;
	if ( !cmd || !weapon || !GET_VARIABLE( g_variables.m_grenade_straight_throw, bool ) ) {
		g_throw = { };
		return;
	}
	if ( cmd->CommandNumber == g_throw.cmd )
		return;

	throw_latch_t next{ };
	next.cmd                  = cmd->CommandNumber;
	const std::uint16_t item  = reinterpret_cast< C_BaseEntity* >( weapon )->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
	if ( item >= 43 && item <= 48 ) {
		const bool attack = cmd->IsHeld( IN_ATTACK ) || cmd->IsHeld( IN_SECOND_ATTACK );
		bool pin          = false;
		float throw_time  = 0.f, strength = 1.f;
		field( weapon, "C_BaseCSGrenade", "m_bPinPulled", pin );
		field( weapon, "C_BaseCSGrenade", "m_fThrowTime", throw_time );
		field( weapon, "C_BaseCSGrenade", "m_flThrowStrength", strength );
		strength = std::clamp( strength, 0.f, 1.f );
		if ( std::fabs( strength - 0.5f ) <= 0.1f )
			strength = 0.5f;
		next.strength = strength;
		next.speed    = throw_velocity( weapon );
		/* same throw window as n_grenade_aim::latch: the client m_fThrowTime lags, so release cmd + k_release_cmds */
		const bool release = pin && !attack;
		if ( release )
			g_release_cmd = next.cmd;
		const bool recent = g_release_cmd && next.cmd > g_release_cmd && next.cmd - g_release_cmd <= k_release_cmds;
		next.window       = throw_time > 0.f || release || recent;
		if ( release )
			g_throw_logged = false;
	}
	g_throw = next;
}

void n_vp_grenade::on_create_move_post( CUserCmd* cmd )
{
	C_CSPlayerPawn* const local = Globals::LocalPlayerPawn;
	if ( !cmd || !local || !GET_VARIABLE( g_variables.m_grenade_straight_throw, bool ) || g_throw.cmd != cmd->CommandNumber || !g_throw.window ||
	     g_throw.speed <= 0.f || !Interfaces::pCSGOInput )
		return;
	const Vector3D* const view = Interfaces::pCSGOInput->GetViewAngles( );
	if ( !view )
		return;

	/* velocity compute_desired_direction: client view, game throw pitch bias */
	float pitch = view->x;
	if ( pitch > 90.f )
		pitch -= 360.f;
	else if ( pitch < -90.f )
		pitch += 360.f;
	pitch -= ( 90.f - std::fabs( pitch ) ) * 10.f / 90.f;
	constexpr float k_rad = k_pi / 180.f;
	const Vector3D desired( std::cos( pitch * k_rad ) * std::cos( view->y * k_rad ), std::cos( pitch * k_rad ) * std::sin( view->y * k_rad ), -std::sin( pitch * k_rad ) );

	const bool post            = Prediction::Post.Valid && Prediction::PostCommand == cmd->CommandNumber;
	const Vector3D predicted   = post ? Prediction::Post.Velocity : local->GetAbsVelocity( );
	const float predicted_sq   = predicted.x * predicted.x + predicted.y * predicted.y + predicted.z * predicted.z;
	if ( predicted_sq < 1.f )
		return;

	const float throw_vel   = std::clamp( g_throw.speed * 0.9f, 15.f, 750.f );
	const float throw_speed = ( g_throw.strength * 0.7f + 0.3f ) * throw_vel;
	const Vector3D contrib  = predicted * 1.25f;
	const float along_len   = contrib.x * desired.x + contrib.y * desired.y + contrib.z * desired.z;
	const Vector3D perp     = contrib - desired * along_len;
	const float perp_sq     = perp.x * perp.x + perp.y * perp.y + perp.z * perp.z;
	if ( perp_sq >= throw_speed * throw_speed )
		return;
	const float total = along_len + std::sqrt( throw_speed * throw_speed - perp_sq );
	if ( total <= 0.f )
		return;
	Vector3D corrected = ( desired * total - contrib ) * ( 1.f / throw_speed );
	const float len    = corrected.Length( );
	if ( len < 0.001f )
		return;
	corrected = corrected * ( 1.f / len );

	const float corrected_pitch = -std::asin( std::clamp( corrected.z, -1.f, 1.f ) ) / k_rad;
	const float corrected_yaw   = std::atan2( corrected.y, corrected.x ) / k_rad;
	float input_pitch           = corrected_pitch;
	for ( int i = 0; i < 16; ++i )
		input_pitch = corrected_pitch + ( 90.f - std::fabs( input_pitch ) ) * 10.f / 90.f;
	input_pitch = std::clamp( input_pitch, -89.f, 89.f );
	if ( !std::isfinite( input_pitch ) || !std::isfinite( corrected_yaw ) )
		return;

	write_view( cmd, input_pitch, corrected_yaw );
	if ( !g_throw_logged ) {
		g_throw_logged = true;
		MESSAGE_INFO( "[vp_grenade] straight throw cmd=%u view %.2f/%.2f -> %.2f/%.2f str=%.2f vel=%.0f post=%d", cmd->CommandNumber, view->x, view->y, input_pitch,
		              corrected_yaw, g_throw.strength, std::sqrt( predicted_sq ), post );
	}
}
