// entity slot walk + schema lookup: same answers as the old code, and how much faster. run checks\entity_perf_test.bat
#define _ALLOW_KEYWORD_MACROS
#define private public
#include "../core/schema/schema.cpp"
#undef private
#include "../valve/functions/entity_slots.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>

void Utils::Console::LogToConsole( ConsoleColor, const char*, const char*, int, const char*, ... ) { }
std::uint8_t* Utils::Memory::SignatureScan( const char*, const char* ) { return nullptr; }

#define CHECK( x ) do { if ( !( x ) ) { std::printf( "FAIL line %d: %s\n", __LINE__, #x ); std::exit( 1 ); } } while ( 0 )

namespace
{
	std::vector< std::vector< std::uint8_t > > g_memory;
	std::uintptr_t g_chunks[ 64 ]{ };

	void clear( ) { g_memory.clear( ); std::memset( g_chunks, 0, sizeof( g_chunks ) ); }
	void put( const int index )
	{
		if ( !g_chunks[ index / 512 ] ) {
			g_memory.emplace_back( 512 * 0x70 );
			g_chunks[ index / 512 ] = reinterpret_cast< std::uintptr_t >( g_memory.back( ).data( ) );
		}
		*reinterpret_cast< std::uintptr_t* >( g_chunks[ index / 512 ] + 0x70 * ( index % 512 ) ) = 0x1000 + index;
	}

	// the game's GetEntityByIndex: one call per index
	__declspec( noinline ) std::uintptr_t by_index( const int index )
	{
		if ( index < 0 || index > 0x7ffe || !g_chunks[ index >> 9 ] )
			return 0;
		return *reinterpret_cast< const std::uintptr_t* >( g_chunks[ index >> 9 ] + 0x70 * ( index & 511 ) );
	}
	int highest( )
	{
		for ( int i = 32767; i >= 0; --i )
			if ( g_chunks[ i / 512 ] && *reinterpret_cast< const std::uintptr_t* >( g_chunks[ i / 512 ] + 0x70 * ( i % 512 ) ) )
				return i;
		return -1;
	}
	std::vector< int > old_walk( const int first )
	{
		std::vector< int > out;
		const int last = highest( );
		for ( int i = first; i <= last; ++i )
			if ( by_index( i ) )
				out.push_back( i );
		return out;
	}
	std::vector< int > new_walk( const int first )
	{
		std::vector< int > out;
		for ( int i = EntitySlots::Next( g_chunks, first - 1 ); i >= 0; i = EntitySlots::Next( g_chunks, i ) )
			if ( by_index( i ) )
				out.push_back( i );
		return out;
	}

	template< class F >
	double us( const int rounds, F&& f )
	{
		const auto t = std::chrono::steady_clock::now( );
		for ( int i = 0; i < rounds; ++i )
			f( );
		return std::chrono::duration< double, std::micro >( std::chrono::steady_clock::now( ) - t ).count( ) / rounds;
	}
}

int main( )
{
	// edges: empty list, first / last slot, chunk borders, start between
	CHECK( EntitySlots::Next( g_chunks, 0 ) == -1 );
	for ( const int i : { 0, 1, 64, 65, 511, 512, 1023, 16384, 32766 } )
		put( i );
	for ( const int first : { 0, 1, 65, 512, 16385, 32766 } )
		CHECK( old_walk( first ) == new_walk( first ) );
	CHECK( EntitySlots::Next( g_chunks, 32767 ) == -1 );

	std::mt19937 rng( 7 );
	for ( int round = 0; round < 300; ++round ) {
		clear( );
		for ( int n = rng( ) % 900; n > 0; --n )
			put( rng( ) % 3 ? rng( ) % 2048 : 16384 + rng( ) % 2048 );
		CHECK( old_walk( 65 ) == new_walk( 65 ) );
		CHECK( old_walk( 1 ) == new_walk( 1 ) );
	}

	// schema: every field, unknown class / field = 0 and nothing inserted
	std::unordered_map< std::string, std::unordered_map< std::string, std::uint32_t > > old;
	std::vector< std::pair< std::string, std::string > > names;
	for ( int c = 0; c < 364; ++c )
		for ( int f = 0; f < 9; ++f ) {
			names.emplace_back( "C_SomeEntityClass" + std::to_string( c ), "m_flSomeFieldName" + std::to_string( f ) );
			old[ names.back( ).first ][ names.back( ).second ] = SchemaManager::schemaData[ names.back( ).first ][ names.back( ).second ] = 16 + c * 64 + f * 4;
		}
	for ( const auto& [ c, f ] : names ) {
		CHECK( SchemaManager::GetOffset( c.c_str( ), f.c_str( ) ) == old[ c ][ f ] );
		CHECK( SchemaManager::FindOffsetIn( c, f ) == old[ c ][ f ] );
	}
	const std::size_t classes = SchemaManager::schemaData.size( );
	CHECK( SchemaManager::GetOffset( "C_Nope", "m_x" ) == 0 && SchemaManager::GetOffset( names[ 0 ].first, "m_x" ) == 0 );
	CHECK( SchemaManager::schemaData.size( ) == classes && SchemaManager::schemaData.find( names[ 0 ].first )->second.size( ) == 9 );
	std::printf( "same results: ok\n" );

	// live sizes ( log 12-18 ): networked entities low, client-only ones at 16384..16760
	clear( );
	for ( int i = 0; i < 500; ++i )
		put( i );
	for ( int i = 16384; i <= 16760; i += 2 )
		put( i );
	volatile std::size_t sink = 0;
	std::vector< const char* > p;
	for ( int i = 0; i < 64; ++i ) {
		const auto& n = names[ i * 51 ];
		p.push_back( n.first.c_str( ) ), p.push_back( n.second.c_str( ) );
	}
	const auto old_get = [ & ]( const std::string& c, const std::string& f ) { return old[ c ][ f ]; };
	const double w0 = us( 3000, [ & ] { sink = old_walk( 65 ).size( ); } ), w1 = us( 3000, [ & ] { sink = new_walk( 65 ).size( ); } );
	const double s0 = us( 20000, [ & ] { for ( int i = 0; i < 128; i += 2 ) sink = old_get( p[ i ], p[ i + 1 ] ); } ) / 64 * 1000;
	const double s1 = us( 20000, [ & ] { for ( int i = 0; i < 128; i += 2 ) sink = SchemaManager::GetOffset( p[ i ], p[ i + 1 ] ); } ) / 64 * 1000;
	std::printf( "entity walk    %7.2f us -> %6.2f us\nschema lookup  %7.1f ns -> %6.1f ns\n", w0, w1, s0, s1 );
}
