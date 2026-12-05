#include "menu_internal.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>

/* phase 1 stubs: every body here is replaced by the feature that owns it ( menu_deps.h ) */

namespace
{
	std::string to_lower( std::string text )
	{
		std::transform( text.begin( ), text.end( ), text.begin( ), []( const unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
		return text;
	}

	/* "Rubik-Regular" == "rubik_regular" == "Rubik Regular" */
	std::string font_key( const std::string& text )
	{
		std::string key = to_lower( text );
		std::erase_if( key, []( const char c ) { return c == ' ' || c == '-' || c == '_'; } );
		return key;
	}

	std::string windows_directory( )
	{
		char directory[ MAX_PATH ]{ };
		return GetWindowsDirectoryA( directory, MAX_PATH ) ? directory : "C:\\Windows";
	}

	void scan_directory( const std::string& directory, std::vector< font_file_t >& out )
	{
		std::error_code error_code{ };

		if ( !std::filesystem::exists( directory, error_code ) || error_code )
			return;

		for ( const std::filesystem::directory_entry& entry :
		      std::filesystem::recursive_directory_iterator( directory, std::filesystem::directory_options::skip_permission_denied, error_code ) ) {
			if ( !entry.is_regular_file( error_code ) || error_code )
				continue;

			if ( !entry.path( ).has_filename( ) )
				continue;

			const std::string extension = to_lower( entry.path( ).extension( ).string( ) );

			if ( extension != ".ttf" && extension != ".otf" && extension != ".ttc" )
				continue;

			const std::u8string stem = entry.path( ).stem( ).u8string( );
			const std::u8string path = entry.path( ).u8string( );

			out.push_back( { std::string( reinterpret_cast< const char* >( stem.c_str( ) ) ), std::string( reinterpret_cast< const char* >( path.c_str( ) ) ) } );
		}
	}

	std::vector< n_screen_image::image_t > s_screen_image_list{ };
	std::string s_screen_image_synced{ };
}

void n_fonts::impl_t::on_attach( )
{
	this->m_font_files.clear( );
	this->m_font_file_names.clear( );

	scan_directory( windows_directory( ) + "\\Fonts", this->m_font_files );

	char user_fonts_directory[ MAX_PATH ]{ };
	if ( ExpandEnvironmentStringsA( "%LOCALAPPDATA%\\Microsoft\\Windows\\Fonts", user_fonts_directory, MAX_PATH ) )
		scan_directory( user_fonts_directory, this->m_font_files );

	std::sort( this->m_font_files.begin( ), this->m_font_files.end( ),
	           []( const font_file_t& a, const font_file_t& b ) { return to_lower( a.m_display_name ) < to_lower( b.m_display_name ); } );

	this->m_font_files.erase( std::unique( this->m_font_files.begin( ), this->m_font_files.end( ),
	                                       []( const font_file_t& a, const font_file_t& b ) {
		                                       return to_lower( a.m_display_name ) == to_lower( b.m_display_name );
	                                       } ),
	                          this->m_font_files.end( ) );

	this->m_font_file_names.reserve( this->m_font_files.size( ) );

	for ( const font_file_t& font_file : this->m_font_files )
		this->m_font_file_names.push_back( font_file.m_display_name );
}

std::string n_fonts::impl_t::find_path( const std::string& display_name )
{
	const std::string lower_name = to_lower( display_name );

	for ( const font_file_t& font_file : this->m_font_files )
		if ( to_lower( font_file.m_display_name ) == lower_name )
			return font_file.m_full_path;

	const std::string key = font_key( display_name );
	for ( const std::string& want : { key, key + "regular" } )
		for ( const font_file_t& font_file : this->m_font_files )
			if ( font_key( font_file.m_display_name ) == want )
				return font_file.m_full_path;

	return windows_directory( ) + "\\Fonts\\" + display_name + ".ttf";
}

int n_utilities::impl_t::create_thread( unsigned long __stdcall function( void* ), void* parameter )
{
	const HANDLE thread = CreateThread( nullptr, 0, function, parameter, 0, nullptr );
	if ( !thread )
		return 0;
	CloseHandle( thread );
	return 1;
}

std::string n_utilities::impl_t::truncate_utf8( const std::string& text, const size_t max_bytes )
{
	if ( text.size( ) <= max_bytes )
		return text;

	size_t end = max_bytes;

	while ( end > 0U && ( static_cast< unsigned char >( text[ end ] ) & 0xC0 ) == 0x80 )
		--end;

	return text.substr( 0, end );
}


void n_misc::exec_cvars( )
{
	for ( const auto& command : split_cvars( GET_VARIABLE( g_variables.m_cvar_list, std::string ), '\n' ) )
		g_interfaces.m_engine_client->client_cmd_unrestricted( command.c_str( ) );
}

std::vector< n_screen_image::image_t >& n_misc::screen_images( const std::string& text )
{
	if ( text != s_screen_image_synced ) {
		s_screen_image_list   = n_screen_image::from_list( text );
		s_screen_image_synced = text;
	}

	return s_screen_image_list;
}

void n_misc::screen_images_commit( std::string& text )
{
	/* a config load landed since the last sync: it wins over this frame's edits */
	if ( text != s_screen_image_synced ) {
		screen_images( text );
		return;
	}

	std::string now = n_screen_image::to_list( s_screen_image_list );
	if ( now == text )
		return;

	text                  = now;
	s_screen_image_synced = std::move( now );
}








/* botox custom_crosshair.cpp, pure imgui */
void n_custom_crosshair::draw_preview_scene( ImDrawList* list, const ImVec2& p0, const float side )
{
	static float s_t = 0.f;
	s_t += ImMin( ImGui::GetIO( ).DeltaTime, 0.1f );

	auto fract = []( double x ) { return static_cast< float >( x - floor( x ) ); };
	auto smooth = []( float a, float b, float x ) {
		const float t = ImClamp( ( x - a ) / ( b - a ), 0.f, 1.f );
		return t * t * ( 3.f - 2.f * t );
	};
	auto noise = [ & ]( float px, float py ) {
		const float ix = floorf( px ), iy = floorf( py ), fx = px - ix, fy = py - iy;
		const float ux = fx * fx * ( 3.f - 2.f * fx ), uy = fy * fy * ( 3.f - 2.f * fy );
		auto g = [ & ]( float ox, float oy ) {
			const double hx = ( ix + ox ) * 2127.1 + ( iy + oy ) * 81.17;
			const double hy = ( ix + ox ) * 1269.5 + ( iy + oy ) * 283.37;
			return ( fract( sin( hx ) * 43758.5453 ) * 2.f - 1.f ) * ( fx - ox ) + ( fract( sin( hy ) * 43758.5453 ) * 2.f - 1.f ) * ( fy - oy );
		};
		const float n = ImLerp( ImLerp( g( 0.f, 0.f ), g( 1.f, 0.f ), ux ), ImLerp( g( 0.f, 1.f ), g( 1.f, 1.f ), ux ), uy );
		return 0.5f + 0.5f * n;
	};

	const float c5 = cosf( -5.f * IM_PI / 180.f ), s5 = sinf( -5.f * IM_PI / 180.f );
	auto shade = [ & ]( float u, float v ) {
		float x = u - 0.5f, y = v - 0.5f;
		const float deg = noise( s_t * 0.1f, x * y );
		const float a   = ( ( deg - 0.5f ) * 720.f + 180.f ) * IM_PI / 180.f;
		const float c = cosf( a ), s = sinf( a );
		const float rx = x * c - y * s, ry = x * s + y * c;
		x = rx;
		y = ry;

		const float speed = s_t * 2.f;
		x += sinf( y * 5.f + speed ) / 30.f;
		y += sinf( x * 7.5f + speed ) / 15.f;

		const float k = smooth( -0.3f, 0.2f, x * c5 - y * s5 );
		const float m = smooth( 0.5f, -0.3f, y );
		const float l1[ 3 ] = { ImLerp( 0.800f, 0.550f, k ), ImLerp( 0.660f, 0.700f, k ), ImLerp( 0.470f, 0.820f, k ) };
		const float l2[ 3 ] = { ImLerp( 0.660f, 0.330f, k ), ImLerp( 0.250f, 0.450f, k ), ImLerp( 0.220f, 0.550f, k ) };
		return IM_COL32( static_cast< int >( ImLerp( l1[ 0 ], l2[ 0 ], m ) * 255.f ), static_cast< int >( ImLerp( l1[ 1 ], l2[ 1 ], m ) * 255.f ),
		                 static_cast< int >( ImLerp( l1[ 2 ], l2[ 2 ], m ) * 255.f ), 255 );
	};

	constexpr int n = 32;
	ImU32 col[ n + 1 ][ n + 1 ];
	for ( int j = 0; j <= n; ++j )
		for ( int i = 0; i <= n; ++i )
			col[ j ][ i ] = shade( static_cast< float >( i ) / n, 1.f - static_cast< float >( j ) / n );

	const float cell = side / n;
	for ( int j = 0; j < n; ++j )
		for ( int i = 0; i < n; ++i )
			list->AddRectFilledMultiColor( ImVec2( p0.x + i * cell, p0.y + j * cell ), ImVec2( p0.x + ( i + 1 ) * cell, p0.y + ( j + 1 ) * cell ),
			                               col[ j ][ i ], col[ j ][ i + 1 ], col[ j + 1 ][ i + 1 ], col[ j + 1 ][ i ] );
}

/* botox custom_crosshair.cpp; names = ch_blend_modes.h kChBlend entries the menu shows */
bool n_custom_crosshair::blend_combo( const char* id, int* mode )
{
	struct entry_t {
		const char* cat;
		const char* name;
		int id;
	};
	static constexpr entry_t k_shown[] = {
		{ "basic", "normal", 0 },        { "basic", "additive", 1 },          { "darken", "darken", 19 },
		{ "darken", "multiply", 4 },     { "darken", "color burn", 17 },      { "lighten", "lighten", 27 },
		{ "lighten", "screen", 29 },     { "lighten", "color dodge", 25 },    { "contrast", "overlay", 60 },
		{ "contrast", "soft light", 36 }, { "contrast", "hard light", 33 },   { "difference", "difference", 53 },
		{ "difference", "exclusion", 56 }, { "difference", "subtract", 3 },   { "color", "hue", 82 },
		{ "color", "color", 81 },        { "color", "luminosity", 85 },
	};

	const int cur       = *mode;
	const char* preview = "normal";
	for ( const entry_t& e : k_shown )
		if ( e.id == cur )
			preview = e.name;

	const bool open = ImGui::BeginCombo( id, preview, ImGuiComboFlags_HeightLargest );
	const bool hovered = !open && ImGui::IsItemHovered( );
	if ( !open )
		return hovered;

	const char* cat = nullptr;
	for ( const entry_t& e : k_shown ) {
		if ( !cat || strcmp( cat, e.cat ) != 0 ) {
			if ( cat )
				ImGui::TextDisabled( "%s", e.cat );
			cat = e.cat;
		}
		ImGui::PushID( e.id );
		if ( ImGui::Selectable( e.name, e.id == cur ) )
			*mode = e.id;
		ImGui::PopID( );
		if ( e.id == cur )
			ImGui::SetItemDefaultFocus( );
	}
	ImGui::EndCombo( );
	return false;
}

