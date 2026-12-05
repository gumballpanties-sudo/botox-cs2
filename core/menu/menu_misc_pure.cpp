#include "menu_deps.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

/* botox misc.cpp string helpers, verbatim */
std::vector< std::string > n_misc::split_cvars( const std::string& value, const char separator )
{
	std::vector< std::string > out;
	std::string part;
	for ( const char c : value + separator ) {
		if ( c != separator && c != '\r' && c != '\n' ) {
			part += c;
			continue;
		}
		const size_t first = part.find_first_not_of( " \t" );
		if ( first != std::string::npos )
			out.push_back( part.substr( first, part.find_last_not_of( " \t" ) - first + 1 ) );
		part.clear( );
	}
	return out;
}

std::vector< n_misc::clantag_frame_t > n_misc::parse_clantag_frames( const std::string& value, float fallback_hold )
{
	std::vector< clantag_frame_t > frames;
	if ( value.empty( ) )
		return frames;

	std::string line;
	for ( const char c : value + '\n' ) {
		if ( c == '\r' )
			continue;
		if ( c != '\n' ) {
			line += c;
			continue;
		}

		clantag_frame_t frame;
		frame.m_hold = fallback_hold;

		const size_t tab = line.rfind( '\t' );
		if ( tab != std::string::npos ) {
			frame.m_hold = std::strtof( line.c_str( ) + tab + 1, nullptr );
			line.resize( tab );
		}

		/* hand-edited configs: 0 would spam the server, nan would never advance */
		if ( std::isnan( frame.m_hold ) )
			frame.m_hold = 1.f;
		frame.m_hold = std::clamp( frame.m_hold, 0.1f, 10.f );

		frame.m_text = g_utilities.truncate_utf8( clantag_clean( line ), 24 );
		frames.push_back( frame );
		line.clear( );
	}

	return frames;
}

std::string n_misc::join_clantag_frames( const std::vector< clantag_frame_t >& frames )
{
	std::string joined;
	for ( size_t i = 0; i < frames.size( ); i++ ) {
		char hold[ 16 ];
		snprintf( hold, sizeof( hold ), "\t%.2f", frames[ i ].m_hold );

		if ( i )
			joined += '\n';
		joined += frames[ i ].m_text + hold;
	}

	return joined;
}

/* mirrors Q_UTF8ToUChar32 + Q_IsValidUChar32 ( tier1 strtools_unicode.cpp ): what it rejects, the scoreboard draws as '?' */
std::string n_misc::clantag_clean( const std::string& text )
{
	const auto* s     = reinterpret_cast< const unsigned char* >( text.data( ) );
	const size_t size = text.size( );

	const auto decode = [ & ]( const size_t at, unsigned& cp ) -> size_t {
		const unsigned char lead = s[ at ];
		const size_t n           = lead < 0x80 ? 1 : lead >= 0xC2 && lead <= 0xDF ? 2 : lead >= 0xE0 && lead <= 0xEF ? 3 : lead >= 0xF0 && lead <= 0xF4 ? 4 : 0;
		if ( !n || at + n > size )
			return 0;

		cp = n == 1 ? lead : lead & ( 0x7Fu >> n );
		for ( size_t i = 1; i < n; i++ ) {
			if ( ( s[ at + i ] & 0xC0 ) != 0x80 )
				return 0;
			cp = cp << 6 | ( s[ at + i ] & 0x3F );
		}

		constexpr unsigned k_min[] = { 0, 0, 0x80, 0x800, 0x10000 };
		return cp >= k_min[ n ] && cp <= 0x10FFFF ? n : 0;
	};

	std::string out;
	for ( size_t at = 0; at < size; ) {
		unsigned cp    = 0;
		const size_t n = decode( at, cp );
		at += n ? n : 1;
		if ( !n )
			continue;

		/* old imgui WM_CHAR path stored each utf-16 half as its own 3-byte char */
		if ( cp >= 0xD800 && cp <= 0xDBFF ) {
			unsigned low   = 0;
			const size_t m = at < size ? decode( at, low ) : 0;
			if ( !m || low < 0xDC00 || low > 0xDFFF )
				continue;

			at += m;
			cp = 0x10000 + ( ( cp - 0xD800 ) << 10 ) + ( low - 0xDC00 );
		}
		else if ( cp >= 0xDC00 && cp <= 0xDFFF )
			continue;

		/* + U+FFFD: engine takes it but draws a '?' box, only ever a decode leftover */
		if ( ( cp & 0xFFFE ) == 0xFFFE || ( cp >= 0xFDD0 && cp <= 0xFDEF ) || cp == 0xFFFD )
			continue;
		if ( cp < 0x20 )
			cp = ' ';

		if ( cp < 0x80 )
			out += static_cast< char >( cp );
		else if ( cp < 0x800 ) {
			out += static_cast< char >( 0xC0 | cp >> 6 );
			out += static_cast< char >( 0x80 | ( cp & 0x3F ) );
		}
		else if ( cp < 0x10000 ) {
			out += static_cast< char >( 0xE0 | cp >> 12 );
			out += static_cast< char >( 0x80 | ( cp >> 6 & 0x3F ) );
			out += static_cast< char >( 0x80 | ( cp & 0x3F ) );
		}
		else {
			out += static_cast< char >( 0xF0 | cp >> 18 );
			out += static_cast< char >( 0x80 | ( cp >> 12 & 0x3F ) );
			out += static_cast< char >( 0x80 | ( cp >> 6 & 0x3F ) );
			out += static_cast< char >( 0x80 | ( cp & 0x3F ) );
		}
	}

	return out;
}
