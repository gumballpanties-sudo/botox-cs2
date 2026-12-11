#pragma once
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>

#include "utils.h"

/* cost per hook / module. PERF_SCOPE( "name" ) times the rest of the block; perf::report( ) logs the top costs every 10 s */
namespace perf
{
	struct slot_t {
		std::atomic< const char* > name{ nullptr };
		std::atomic< std::uint64_t > ticks{ 0 }, calls{ 0 }, max{ 0 };
	};

	inline slot_t g_slots[ 640 ];
	inline std::atomic< int > g_count{ 0 };

	inline std::int64_t now( )
	{
		LARGE_INTEGER t;
		QueryPerformanceCounter( &t );
		return t.QuadPart;
	}

	inline double freq( )
	{
		LARGE_INTEGER f;
		QueryPerformanceFrequency( &f );
		return static_cast< double >( f.QuadPart );
	}

	inline slot_t* slot( const char* name )
	{
		const int i = g_count.fetch_add( 1 );
		if ( i >= static_cast< int >( std::size( g_slots ) ) )
			return nullptr;
		g_slots[ i ].name.store( name );
		return &g_slots[ i ];
	}

	struct scope_t {
		slot_t* const s;
		const std::int64_t start;
		explicit scope_t( slot_t* const s ) : s( s ), start( now( ) ) { }
		~scope_t( )
		{
			if ( !s )
				return;
			const std::uint64_t d = static_cast< std::uint64_t >( now( ) - start );
			s->ticks.fetch_add( d, std::memory_order_relaxed );
			s->calls.fetch_add( 1, std::memory_order_relaxed );
			std::uint64_t m = s->max.load( std::memory_order_relaxed );
			while ( d > m && !s->max.compare_exchange_weak( m, d, std::memory_order_relaxed ) ) { }
		}
	};

	/* one caller only ( Present ) */
	inline void report( )
	{
		static const double f = freq( );
		static std::int64_t last = now( );
		const std::int64_t t = now( );
		const double secs = static_cast< double >( t - last ) / f;
		if ( secs < 10.0 )
			return;
		last = t;

		struct row_t {
			const char* name;
			double ms_s, avg_us, max_us, calls_s;
		};
		static row_t rows[ std::size( g_slots ) ];
		int n = 0;
		const int count = ( std::min )( g_count.load( ), static_cast< int >( std::size( g_slots ) ) );
		for ( int i = 0; i < count; ++i ) {
			slot_t& s                 = g_slots[ i ];
			const char* const name    = s.name.load( );
			const std::uint64_t ticks = s.ticks.exchange( 0 ), calls = s.calls.exchange( 0 ), max = s.max.exchange( 0 );
			if ( !name || !calls )
				continue;
			rows[ n++ ] = { name, ticks / f * 1000.0 / secs, ticks / f * 1e6 / calls, max / f * 1e6, calls / secs };
		}
		std::sort( rows, rows + n, [ ]( const row_t& a, const row_t& b ) { return a.ms_s > b.ms_s; } );

		MESSAGE_INFO( "[perf] last %.1f s, sorted by ms per second ( 10 ms/s = 1 %% of a frame budget gone at any fps ), max = worst single call:", secs );
		if ( g_count.load( ) > static_cast< int >( std::size( g_slots ) ) )
			MESSAGE_ERROR( "[perf] slot table full ( %d wanted ): some scopes not timed, raise g_slots", g_count.load( ) );
		for ( int i = 0; i < n && i < 30; ++i ) {
			if ( rows[ i ].ms_s < 0.5 && rows[ i ].max_us < 2000.0 )
				continue;
			MESSAGE_INFO( "[perf] %-44s %8.2f ms/s  avg %8.1f us  max %9.1f us  %7.0f calls/s", rows[ i ].name, rows[ i ].ms_s, rows[ i ].avg_us, rows[ i ].max_us,
			              rows[ i ].calls_s );
		}
	}
}

#define PERF_CAT2( a, b ) a##b
#define PERF_CAT( a, b ) PERF_CAT2( a, b )
#define PERF_SCOPE_I( name, n )                                                 \
	static perf::slot_t* const PERF_CAT( perf_slot_, n ) = perf::slot( name ); \
	const perf::scope_t PERF_CAT( perf_scope_, n )( PERF_CAT( perf_slot_, n ) )
#define PERF_SCOPE( name ) PERF_SCOPE_I( name, __COUNTER__ )
