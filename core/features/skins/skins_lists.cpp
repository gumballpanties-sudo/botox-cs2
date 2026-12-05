#include "skins_econ.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
	using n_skins_econ::kit_raw_t;
	using n_skins_econ::valid_ptr;

	struct kit_owner_t {
		int m_id;
		const char* m_owner;
	};

	constexpr kit_owner_t k_kit_owners[] = {
#include "kit_owners.inc"
	};

	const char* kit_owner( int id )
	{
		const auto it = std::lower_bound( std::begin( k_kit_owners ), std::end( k_kit_owners ), id,
		                                  []( const kit_owner_t& row, int key ) { return row.m_id < key; } );
		return it != std::end( k_kit_owners ) && it->m_id == id ? it->m_owner : nullptr;
	}

	void copy_str( char* dst, std::size_t size, const char* src )
	{
		std::size_t i = 0;
		if ( valid_ptr( src ) )
			for ( ; i + 1 < size && src[ i ]; i++ )
				dst[ i ] = src[ i ];
		dst[ i ] = '\0';
	}

	// CPaintKit: id +0, name +8, description_tag +0x18, rarity +0x44, use_legacy_model +0xae ( client 0x18113d2c0 )
	void fill_paint_kit( kit_raw_t& out, const std::uint8_t* kit )
	{
		out.m_id     = *reinterpret_cast< const int* >( kit );
		out.m_rarity = *reinterpret_cast< const int* >( kit + 0x44 );
		out.m_legacy = *reinterpret_cast< const bool* >( kit + 0xae );
		copy_str( out.m_name, sizeof( out.m_name ), *reinterpret_cast< const char* const* >( kit + 0x8 ) );
		copy_str( out.m_token, sizeof( out.m_token ), *reinterpret_cast< const char* const* >( kit + 0x18 ) );
	}

	// CStickerKit: id +0, name +8, item_name +0x18 ( client 0x18113df40 )
	void fill_sticker_kit( kit_raw_t& out, const std::uint8_t* kit )
	{
		out.m_id     = *reinterpret_cast< const int* >( kit );
		out.m_rarity = 0;
		out.m_legacy = false;
		copy_str( out.m_name, sizeof( out.m_name ), *reinterpret_cast< const char* const* >( kit + 0x8 ) );
		copy_str( out.m_token, sizeof( out.m_token ), *reinterpret_cast< const char* const* >( kit + 0x18 ) );
	}

	const char* const k_latin1_fold = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

	// imgui font is ascii: fold latin-1 accents, drop the rest
	std::string ascii_fold( const char* text )
	{
		std::string out{ };
		for ( const auto* p = reinterpret_cast< const unsigned char* >( text ); p && *p; p++ ) {
			if ( *p < 0x80 ) {
				out += static_cast< char >( *p );
			} else if ( *p == 0xC3 && p[ 1 ] >= 0x80 && p[ 1 ] <= 0xBF ) {
				out += k_latin1_fold[ p[ 1 ] - 0x80 ];
				p++;
			}
		}
		while ( !out.empty( ) && out.back( ) == ' ' )
			out.pop_back( );
		return out;
	}

	std::string lower( std::string text )
	{
		std::transform( text.begin( ), text.end( ), text.begin( ), []( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
		return text;
	}

	std::string csgo_dir( )
	{
		char path[ MAX_PATH ]{ };
		if ( !GetModuleFileNameA( GetModuleHandleA( "client.dll" ), path, MAX_PATH ) )
			return { };
		std::string dir = path;
		for ( int i = 0; i < 3; i++ ) {
			const auto slash = dir.find_last_of( "\\/" );
			if ( slash == std::string::npos )
				return { };
			dir.erase( slash );
		}
		return dir;
	}
}

void* n_skins_econ::create_interface( const char* module, const char* name )
{
	const HMODULE handle = GetModuleHandleA( module );
	using fn_t           = void* ( * )( const char*, int* );
	const auto fn        = handle ? reinterpret_cast< fn_t >( GetProcAddress( handle, "CreateInterface" ) ) : nullptr;
	return fn ? fn( name, nullptr ) : nullptr;
}

void* n_skins_econ::item_schema( )
{
	// client 1.42.0.1 GetEconItemSystem ( 0x181190890 ): mov rax, [singleton]; singleton +8 = CEconItemSchema ( 0x978 )
	static std::uint8_t* singleton = [ ] {
		const auto hit = Utils::Memory::SignatureScan( "client.dll", "48 83 EC 28 48 8B 05 ? ? ? ? 48 85 C0 0F 85 ? ? ? ? 48 89 5C 24 30 B9 10 00 00 00" );
		return hit ? Utils::Memory::RelativeAddress( hit + 4, 3, 7 ) : nullptr;
	}( );

	if ( !singleton )
		return nullptr;

	const auto system = *reinterpret_cast< std::uint8_t** >( singleton );
	if ( !valid_ptr( system ) )
		return nullptr;

	void* schema = *reinterpret_cast< void** >( system + 0x8 );
	return valid_ptr( schema ) ? schema : nullptr;
}

// CEconItemSchema +0x2a0 paint kits: count +0, alloc +4, nodes +8 ( 0x20 each, left +0, CPaintKit* +0x18 ), left == index = free node
void* n_skins_econ::find_paint_kit( int id )
{
	auto* schema = static_cast< std::uint8_t* >( item_schema( ) );
	if ( !schema || id <= 0 )
		return nullptr;

	__try {
		const auto map   = schema + 0x2a0;
		const int count  = *reinterpret_cast< int* >( map );
		const int alloc  = *reinterpret_cast< int* >( map + 0x4 ) & 0x7fffffff;
		const auto nodes = *reinterpret_cast< std::uint8_t** >( map + 0x8 );
		if ( count <= 0 || count > 100000 || !valid_ptr( nodes ) )
			return nullptr;

		for ( int i = 0; i < count && i < alloc; i++ ) {
			const auto node = nodes + static_cast< std::size_t >( i ) * 0x20;
			if ( *reinterpret_cast< int* >( node ) == i )
				continue;

			const auto kit = *reinterpret_cast< std::uint8_t** >( node + 0x18 );
			if ( valid_ptr( kit ) && *reinterpret_cast< int* >( kit ) == id )
				return kit;
		}
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
	}
	return nullptr;
}

bool n_skins_econ::paint_kit_legacy( int id )
{
	const auto kit = static_cast< std::uint8_t* >( find_paint_kit( id ) );
	if ( !kit )
		return false;

	__try {
		return *reinterpret_cast< bool* >( kit + 0xae );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return false;
	}
}

int n_skins_econ::read_paint_kits( kit_raw_t* out, int max )
{
	auto* schema = static_cast< std::uint8_t* >( item_schema( ) );
	if ( !schema )
		return 0;

	int n = 0;
	__try {
		const auto map   = schema + 0x2a0;
		const int count  = *reinterpret_cast< int* >( map );
		const int alloc  = *reinterpret_cast< int* >( map + 0x4 ) & 0x7fffffff;
		const auto nodes = *reinterpret_cast< std::uint8_t** >( map + 0x8 );
		if ( count <= 0 || count > 100000 || !valid_ptr( nodes ) )
			return 0;

		for ( int i = 0; i < count && i < alloc && n < max; i++ ) {
			const auto node = nodes + static_cast< std::size_t >( i ) * 0x20;
			if ( *reinterpret_cast< int* >( node ) == i )
				continue;

			const auto kit = *reinterpret_cast< std::uint8_t** >( node + 0x18 );
			if ( valid_ptr( kit ) )
				fill_paint_kit( out[ n++ ], kit );
		}
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return 0;
	}
	return n;
}

// CUtlRBTree< int, T* >: alloc +0xc, nodes +0x10, root +0x18; node 0x20 ( left +0, right +4, key +0x10, T* +0x18 ) ( client 0x1810e3430 / 0x1810e2a90 )
static int read_tree( std::uintptr_t map_offset, kit_raw_t* out, int max )
{
	auto* schema = static_cast< std::uint8_t* >( n_skins_econ::item_schema( ) );
	if ( !schema )
		return 0;

	int n = 0;
	__try {
		const auto map   = schema + map_offset;
		const int alloc  = *reinterpret_cast< int* >( map + 0xc ) & 0x7fffffff;
		const auto nodes = *reinterpret_cast< std::uint8_t** >( map + 0x10 );
		const int root   = *reinterpret_cast< int* >( map + 0x18 );
		if ( alloc <= 0 || alloc > 200000 || !valid_ptr( nodes ) || root < 0 || root >= alloc )
			return 0;

		int stack[ 256 ];
		int top     = 0;
		int visited = 0;
		stack[ top++ ] = root;

		while ( top > 0 && n < max && visited++ < alloc ) {
			const int index = stack[ --top ];
			const auto node = nodes + static_cast< std::size_t >( index ) * 0x20;

			const auto kit = *reinterpret_cast< std::uint8_t** >( node + 0x18 );
			if ( valid_ptr( kit ) && *reinterpret_cast< int* >( kit ) == *reinterpret_cast< int* >( node + 0x10 ) )
				fill_sticker_kit( out[ n++ ], kit );

			for ( int child = 0; child < 2; child++ ) {
				const int next = *reinterpret_cast< int* >( node + child * 4 );
				if ( next >= 0 && next < alloc && top < 256 )
					stack[ top++ ] = next;
			}
		}
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return 0;
	}
	return n;
}

int n_skins_econ::read_sticker_kits( kit_raw_t* out, int max ) { return read_tree( 0x2c0, out, max ); }

const char* n_skins_econ::localize( const char* token )
{
	// localize.dll CLocalize vtable[18] = Find( token ), '#' prefix optional, null on miss
	static void* iface = create_interface( "localize.dll", "Localize_001" );
	if ( !iface || !token || !*token )
		return nullptr;

	using find_fn = const char*( __fastcall* )( void*, const char* );
	return ( *reinterpret_cast< find_fn** >( iface ) )[ 18 ]( iface, token );
}

void n_skins::impl_t::init_parser( )
{
	if ( this->m_parser_done )
		return;

	// menu calls this every frame: schema only exists once the client built it
	static unsigned long long next_try = 0;
	const unsigned long long now       = GetTickCount64( );
	if ( now < next_try )
		return;
	next_try = now + 1000;

	std::vector< kit_raw_t > raw( 4096 );
	const int paint_count = n_skins_econ::read_paint_kits( raw.data( ), static_cast< int >( raw.size( ) ) );
	if ( paint_count <= 0 )
		return;

	struct row_t {
		std::string m_display;
		int m_id;
		std::string m_code;
	};

	std::vector< row_t > skins{ }, gloves{ };
	for ( int i = 0; i < paint_count; i++ ) {
		const auto& kit = raw[ i ];
		const std::string code = kit.m_name;
		if ( kit.m_id <= 0 || code.empty( ) || code == "default" || code == "workshop_default" )
			continue;

		const std::string token = kit.m_token[ 0 ] ? kit.m_token : "#PaintKit_" + code + "_Tag";
		const char* localized   = n_skins_econ::localize( token.c_str( ) );
		std::string display     = ascii_fold( localized ? localized : code.c_str( ) );
		if ( display.empty( ) )
			continue;

		if ( const char* owner = kit_owner( kit.m_id ) )
			display += std::string( " (" ) + owner + ")";

		const bool glove = kit.m_id >= 10000 || code.rfind( "glove_", 0 ) == 0;
		( glove ? gloves : skins ).push_back( { display, kit.m_id, code } );
	}

	const auto finish = []( std::vector< row_t >& rows, std::vector< paint_kit_entry_t >& out ) {
		std::unordered_map< std::string, int > count{ };
		for ( const auto& row : rows )
			count[ row.m_display ]++;

		for ( auto& row : rows )
			if ( count[ row.m_display ] > 1 )
				row.m_display += " [" + row.m_code + "]";

		std::sort( rows.begin( ), rows.end( ), []( const row_t& a, const row_t& b ) {
			return a.m_display != b.m_display ? a.m_display < b.m_display : a.m_id < b.m_id;
		} );

		out.clear( );
		for ( const auto& row : rows )
			out.push_back( { row.m_id, row.m_display } );
	};

	finish( skins, this->m_parser_skins );
	finish( gloves, this->m_parser_gloves );

	// stickers ( StickerKit_ only, sprays / patches can't sit in a weapon slot ): "name", duplicates "name (codename)", a-z
	const auto named_list = [ & ]( int count, const char* token_prefix, std::vector< paint_kit_entry_t >& out ) {
		std::vector< row_t > rows{ };
		std::unordered_map< std::string, int > seen{ };
		for ( int i = 0; i < count; i++ ) {
			const auto& kit = raw[ i ];
			if ( kit.m_id <= 0 || ( token_prefix && std::strncmp( kit.m_token, token_prefix, std::strlen( token_prefix ) ) != 0 ) )
				continue;

			const char* localized = n_skins_econ::localize( kit.m_token );
			std::string display   = ascii_fold( localized ? localized : kit.m_name );
			if ( display.empty( ) )
				continue;

			seen[ display ]++;
			rows.push_back( { display, kit.m_id, kit.m_name } );
		}

		for ( auto& row : rows )
			if ( seen[ row.m_display ] > 1 )
				row.m_display += " (" + row.m_code + ")";

		std::sort( rows.begin( ), rows.end( ), []( const row_t& a, const row_t& b ) {
			const std::string la = lower( a.m_display ), lb = lower( b.m_display );
			return la != lb ? la < lb : a.m_id < b.m_id;
		} );

		out.clear( );
		for ( const auto& row : rows )
			out.push_back( { row.m_id, row.m_display } );
	};

	raw.assign( 16384, { } );
	named_list( n_skins_econ::read_sticker_kits( raw.data( ), static_cast< int >( raw.size( ) ) ), "#StickerKit_", this->m_parser_stickers );

	this->m_parser_done = true;

	char line[ 160 ];
	snprintf( line, sizeof( line ), "skins | item schema: %d skins, %d glove kits, %d sticker kits", static_cast< int >( this->m_parser_skins.size( ) ),
	          static_cast< int >( this->m_parser_gloves.size( ) ), static_cast< int >( this->m_parser_stickers.size( ) ) );
	g_console.print( line );
}

// loose files under game\csgo only ( vpk contents are the built-in agents ). csgo "models/player" .mdl = cs2 agents / characters .vmdl
std::vector< std::string > n_utilities::impl_t::game_files( const char* sub_dir, const char* ext )
{
	std::vector< std::string > out{ };
	const std::string root = csgo_dir( );
	if ( root.empty( ) || !sub_dir || !ext )
		return out;

	std::vector< std::string > dirs{ sub_dir };
	std::string want = ext;
	if ( !_stricmp( sub_dir, "models/player" ) && !_stricmp( ext, ".mdl" ) ) {
		dirs = { "agents/models", "characters/models" };
		want = ".vmdl";
	}

	std::error_code ec{ };
	for ( const auto& dir : dirs ) {
		const std::filesystem::path base = root + "\\" + dir;
		if ( !std::filesystem::exists( base, ec ) )
			continue;

		for ( auto it = std::filesystem::recursive_directory_iterator( base, ec ); !ec && it != std::filesystem::recursive_directory_iterator( );
		      it.increment( ec ) ) {
			if ( !it->is_regular_file( ec ) )
				continue;

			const auto u8 = it->path( ).lexically_relative( root ).generic_u8string( );
			std::string rel( reinterpret_cast< const char* >( u8.data( ) ), u8.size( ) );
			const std::string low = lower( rel );

			if ( low.size( ) > want.size( ) + 2 && low.compare( low.size( ) - want.size( ) - 2, std::string::npos, lower( want ) + "_c" ) == 0 )
				rel.resize( rel.size( ) - 2 );
			else if ( !( low.size( ) > want.size( ) && low.compare( low.size( ) - want.size( ), std::string::npos, lower( want ) ) == 0 ) )
				continue;

			out.push_back( rel );
		}
	}

	std::sort( out.begin( ), out.end( ) );
	out.erase( std::unique( out.begin( ), out.end( ) ), out.end( ) );
	return out;
}

// cs2 has no mdl body flag to read: filter arms / gloves / part models by name
bool n_utilities::impl_t::is_player_mdl( const std::string& rel )
{
	static constexpr const char* k_parts[] = { "nohitbox", "no_hitbox", "hitbox", "cloth", "swim", "prefab", "arm",  "glove", "_lod", "gib",
		                                       "phys",     "ragdoll",   "attach", "_part", "helmet", "hat",  "mask", "prop",  "normal", "sleeve" };

	const auto slash       = rel.find_last_of( "\\/" );
	const std::string stem = lower( rel.substr( slash == std::string::npos ? 0 : slash + 1 ) );
	if ( stem.empty( ) || std::isdigit( static_cast< unsigned char >( stem[ 0 ] ) ) )
		return false;

	for ( const char* part : k_parts )
		if ( stem.find( part ) != std::string::npos )
			return false;

	return true;
}
