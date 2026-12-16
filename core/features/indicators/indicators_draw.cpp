#include "indicators.h"

#include <d3d11.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <format>
#include <functional>
#include <memory>
#include <random>
#include <unordered_map>

#include "migoo.h"
#include "shot_stamina_core.h"
#include "../../menu/menu.h"
#include "../../menu/particle_shapes.h"
#include "../../../valve/structs/c_user_cmd.h"

using n_indicators::snapshot_t;

namespace
{
	/* render thread only: csgo g_render.m_draw_data, replayed in order at the end of draw( ) */
	std::vector< std::function< void( ImDrawList* ) > > s_q;
	const snapshot_t* s_snap = nullptr;

	float deg2rad( const float d ) { return d * 0.017453292f; }

	float real_time( ) { return n_indicators::real_now( ); }

	/* botox check_input: 0 always ( off while the menu is open ), 1 hold, 2 toggle on release */
	bool check_input( const key_bind_t& bind )
	{
		DWORD process = 0;
		GetWindowThreadProcessId( GetForegroundWindow( ), &process );
		const bool focused = process == GetCurrentProcessId( );
		const bool blocked = g_menu.m_opened || !focused;
		const auto down    = [ & ]( const int key ) { return key > 0 && key < 256 && focused && ( GetAsyncKeyState( key ) & 0x8000 ) != 0; };

		switch ( bind.m_key_style ) {
		case 0: return !g_menu.m_opened;
		case 1: return down( bind.m_key ) && !blocked;
		case 2: {
			/* ponytail: polled edge, a press + release between two frames is missed */
			static std::unordered_map< const key_bind_t*, std::pair< bool, bool > > s_state;
			auto& [ was_down, on ] = s_state[ &bind ];
			const bool is_down     = down( bind.m_key );
			if ( was_down && !is_down && !blocked )
				on = !on;
			was_down = is_down;
			return on;
		}
		default: return false;
		}
	}

	ImFont* indicator_font( const float scale, float& font_size )
	{
		ImFont* base = g_render.m_custom_fonts[ e_custom_font_names::custom_font_name_indicator ];
		if ( !base )
			base = g_render.m_fonts[ e_font_names::font_name_indicator_29 ];
		const float s = std::clamp( scale, k_indicator_scale_min, k_indicator_scale_max );
		font_size     = base ? base->FontSize * s : 0.f;
		return base;
	}

	/* csgo n_render::text: the indicator font's own flags pick the look over the caller's */
	void plain_text( ImDrawList* dl, ImFont* font, const ImVec2 pos, const std::string& text, const ImU32 color, const ImU32 outline_color, int flags,
	                 float fs )
	{
		if ( !font )
			return;
		if ( fs <= 0.f )
			fs = font->FontSize;
		if ( font == g_render.m_custom_fonts[ e_custom_font_names::custom_font_name_indicator ] &&
		     g_render.m_custom_text_flags[ e_custom_font_names::custom_font_name_indicator ] )
			flags = g_render.m_custom_text_flags[ e_custom_font_names::custom_font_name_indicator ];

		dl->PushTextureID( font->ContainerAtlas->TexID );
		if ( flags & text_flag_dropshadow )
			dl->AddText( font, fs, ImVec2( pos.x + 1.f, pos.y + 1.f ), outline_color, text.c_str( ) );
		if ( flags & text_flag_outline )
			for ( int dy = -1; dy <= 1; ++dy )
				for ( int dx = -1; dx <= 1; ++dx )
					if ( dx || dy )
						dl->AddText( font, fs, ImVec2( pos.x + dx, pos.y + dy ), outline_color, text.c_str( ) );
		dl->AddText( font, fs, pos, color, text.c_str( ) );
		dl->PopTextureID( );
	}

	float rido_lerp( const float current, const float target, const float smooth, const float dt )
	{
		return current + ( target - current ) * ( 1.f - std::exp( -smooth * 0.96f * dt ) );
	}

	struct indicator_colors_t {
		c_color m_text;
		c_color m_shadow;
		c_color m_outline;
	};

	struct shadow_opts_t {
		bool m_on;
		float m_blur;
		c_color m_color         = c_color( 0.f, 0.f, 0.f, 1.f );
		bool m_outline          = false;
		c_color m_outline_color = c_color( 0.f, 0.f, 0.f, 1.f );
		int m_outline_px        = 1;
		float m_off_x           = 1.f;
		float m_off_y           = 1.f;
	};

	c_color shadow_at( const c_color& tint, const float a )
	{
		return c_color( tint.base< e_color_type::color_type_r >( ), tint.base< e_color_type::color_type_g >( ), tint.base< e_color_type::color_type_b >( ),
		                a * tint.base< e_color_type::color_type_a >( ) );
	}

	ImU32 shadow_u32( const c_color& tint, const float a )
	{
		return ImColor( tint.base< e_color_type::color_type_r >( ), tint.base< e_color_type::color_type_g >( ), tint.base< e_color_type::color_type_b >( ),
		                a * tint.base< e_color_type::color_type_a >( ) );
	}

	shadow_opts_t shadow_opts_of( const bool on, const float blur, const c_color& color, const std::uint32_t outline, const std::uint32_t outline_color,
	                              const std::uint32_t outline_px, const std::uint32_t shadow_x, const std::uint32_t shadow_y )
	{
		const auto& font_flags = GET_VARIABLE( g_variables.m_indicator_font_flags, std::vector< bool > );
		const bool font_on      = font_flags.size( ) == e_font_flags::font_flag_max && font_flags[ e_font_flags::font_flag_dropshadow ];
		const bool font_outline = font_flags.size( ) == e_font_flags::font_flag_max && font_flags[ e_font_flags::font_flag_outline ];

		return { on || font_on,
			     blur,
			     color,
			     GET_VARIABLE( outline, bool ) || font_outline,
			     GET_VARIABLE( outline_color, c_color ),
			     std::clamp( GET_VARIABLE( outline_px, int ), 1, 5 ),
			     static_cast< float >( GET_VARIABLE( shadow_x, int ) ),
			     static_cast< float >( GET_VARIABLE( shadow_y, int ) ) };
	}

	indicator_colors_t key_colors_plain( const c_color& shadow_tint, const c_color& outline_tint )
	{
		const c_color base = GET_VARIABLE( g_variables.m_key_color, c_color );
		const float a      = base.base< e_color_type::color_type_a >( );
		return { base, shadow_at( shadow_tint, a ), shadow_at( outline_tint, a ) };
	}

	indicator_colors_t key_colors_at( const float t, const bool shadow_detect, const c_color& shadow_tint, const bool predicted, const c_color& outline_tint )
	{
		const c_color base = GET_VARIABLE( g_variables.m_key_color, c_color );
		const c_color hit  = predicted ? GET_VARIABLE( g_variables.m_key_color_predict, c_color ) : GET_VARIABLE( g_variables.m_key_color_success, c_color );

		const auto blend = [ & ]( const c_color& from, const c_color& to, const float alpha ) {
			return c_color( std::lerp( from.base< e_color_type::color_type_r >( ), to.base< e_color_type::color_type_r >( ), t ),
			                std::lerp( from.base< e_color_type::color_type_g >( ), to.base< e_color_type::color_type_g >( ), t ),
			                std::lerp( from.base< e_color_type::color_type_b >( ), to.base< e_color_type::color_type_b >( ), t ), alpha );
		};

		if ( shadow_detect ) {
			const float a = base.base< e_color_type::color_type_a >( );
			return { base, blend( shadow_tint, hit, a * shadow_tint.base< e_color_type::color_type_a >( ) ),
				     blend( outline_tint, hit, a * outline_tint.base< e_color_type::color_type_a >( ) ) };
		}

		const c_color text = blend( base, hit, std::lerp( base.base< e_color_type::color_type_a >( ), hit.base< e_color_type::color_type_a >( ), t ) );

		return { text, shadow_at( shadow_tint, text.base< e_color_type::color_type_a >( ) ), shadow_at( outline_tint, text.base< e_color_type::color_type_a >( ) ) };
	}

	struct key_pending_t {
		e_keybind_labels m_id;
		std::string m_text;
		bool m_detect;
		bool m_success;
		bool m_active;
		bool m_predicted = false;
	};
}

struct mito_ent_t {
	char m_text[ 56 ];
	ImU32 m_col;
	ImU32 m_shadow;
	ImU32 m_outline;
	float m_anim;
	float m_raw;
	ImVec2 m_size;
	ImVec2 m_pos;
	float m_rgb[ 3 ];
	ImVec2 m_piv;
	float m_sx;
	float m_sy;
	ImFont* m_font;
	float m_fs;
};

struct mito_frame_t {
	ImFont* m_font = nullptr;
	float m_fs     = 0.f;
	bool m_axis_x  = true;
	float m_blur   = 0.f;
	bool m_squash  = false;
	ImVec2 m_off   = ImVec2( 1.f, 1.f );
	int m_ring_px  = 1;
	int m_n        = 0;
	mito_ent_t m_ents[ label_max ]{ };
	bool m_in[ label_max ]{ };
	int m_parent[ label_max ]{ };
};

/* ---- per-frame texture pool ( csgo d3d9 MANAGED / DYNAMIC -> d3d11 DYNAMIC B8G8R8A8 = same 0xAARRGGBB texels ) ---- */
struct frame_tex_t {
	ID3D11Texture2D* m_tex          = nullptr;
	ID3D11ShaderResourceView* m_srv = nullptr;
	ID3D11Device* m_dev             = nullptr;
	int m_dim                       = 0;
	int m_w = 0, m_h = 0;
	std::uint64_t m_key = 0;
};

static frame_tex_t s_frame_tex[ 64 ];
static int s_frame_tex_next = 0, s_frame_tex_frame = -1;

/* hazard: ImGui_ImplDX11_Data ( ext/imgui/imgui_impl_dx11.cpp ) starts with device, context */
static ID3D11Device* dx_device( )
{
	void* const backend = ImGui::GetCurrentContext( ) ? ImGui::GetIO( ).BackendRendererUserData : nullptr;
	return backend ? static_cast< ID3D11Device** >( backend )[ 0 ] : nullptr;
}

static ID3D11DeviceContext* dx_context( )
{
	void* const backend = ImGui::GetCurrentContext( ) ? ImGui::GetIO( ).BackendRendererUserData : nullptr;
	return backend ? reinterpret_cast< ID3D11DeviceContext** >( backend )[ 1 ] : nullptr;
}

static void frame_tex_release( frame_tex_t& t )
{
	if ( t.m_srv )
		t.m_srv->Release( );
	if ( t.m_tex )
		t.m_tex->Release( );
	t = { };
}

void n_indicators::release_textures( )
{
	for ( frame_tex_t& t : s_frame_tex )
		frame_tex_release( t );
}

static frame_tex_t* frame_tex_next( )
{
	if ( ImGui::GetFrameCount( ) != s_frame_tex_frame ) {
		s_frame_tex_frame = ImGui::GetFrameCount( );
		s_frame_tex_next  = 0;
	}

	return s_frame_tex_next < static_cast< int >( std::size( s_frame_tex ) ) ? &s_frame_tex[ s_frame_tex_next ] : nullptr;
}

static const frame_tex_t* frame_tex_cached( const std::uint64_t key )
{
	frame_tex_t* const t = frame_tex_next( );
	if ( !t || !key || t->m_key != key || !t->m_srv || t->m_dev != dx_device( ) )
		return nullptr;

	++s_frame_tex_next;
	return t;
}

static const frame_tex_t* frame_tex_upload( const unsigned int* px, const int w, const int h, const std::uint64_t key, const char*& stage, HRESULT& hr )
{
	stage = "pool dry";
	hr    = E_OUTOFMEMORY;
	if ( !frame_tex_next( ) )
		return nullptr;

	ID3D11Device* const device       = dx_device( );
	ID3D11DeviceContext* const ctx   = dx_context( );
	stage                            = "no device";
	hr                               = E_POINTER;
	if ( !device || !ctx )
		return nullptr;

	int dim = 32;
	while ( dim < w || dim < h )
		dim <<= 1;

	stage = "too big";
	hr    = E_INVALIDARG;
	if ( dim > 1024 )
		return nullptr;

	frame_tex_t& t = s_frame_tex[ s_frame_tex_next ];
	if ( t.m_dev != device || t.m_dim < dim ) {
		frame_tex_release( t );

		D3D11_TEXTURE2D_DESC desc{ };
		desc.Width            = static_cast< UINT >( dim );
		desc.Height           = static_cast< UINT >( dim );
		desc.MipLevels        = 1;
		desc.ArraySize        = 1;
		desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage            = D3D11_USAGE_DYNAMIC;
		desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
		desc.CPUAccessFlags   = D3D11_CPU_ACCESS_WRITE;

		stage = "CreateTexture2D";
		hr    = device->CreateTexture2D( &desc, nullptr, &t.m_tex );
		if ( SUCCEEDED( hr ) && t.m_tex ) {
			stage = "CreateShaderResourceView";
			hr    = device->CreateShaderResourceView( t.m_tex, nullptr, &t.m_srv );
		}
		if ( FAILED( hr ) || !t.m_tex || !t.m_srv ) {
			frame_tex_release( t );
			return nullptr;
		}

		t.m_dev = device;
		t.m_dim = dim;
	}

	stage   = "Map";
	t.m_key = 0;
	D3D11_MAPPED_SUBRESOURCE mapped{ };
	hr = ctx->Map( t.m_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped );
	if ( FAILED( hr ) )
		return nullptr;

	/* DISCARD leaves the rest undefined: clear the one texel column and row just past the box, the only ones its edge can reach */
	for ( int y = 0; y < h; ++y ) {
		unsigned int* row = reinterpret_cast< unsigned int* >( static_cast< unsigned char* >( mapped.pData ) + static_cast< std::size_t >( mapped.RowPitch ) * y );
		std::memcpy( row, px + static_cast< std::size_t >( w ) * y, static_cast< std::size_t >( w ) * 4 );
		if ( w < t.m_dim )
			row[ w ] = 0;
	}
	if ( h < t.m_dim )
		std::memset( static_cast< unsigned char* >( mapped.pData ) + static_cast< std::size_t >( mapped.RowPitch ) * h, 0,
		             static_cast< std::size_t >( w < t.m_dim ? w + 1 : w ) * 4 );
	ctx->Unmap( t.m_tex, 0 );

	t.m_w   = w;
	t.m_h   = h;
	t.m_key = key;
	++s_frame_tex_next;
	return &t;
}

static std::vector< unsigned char > s_soft_cov;
static std::vector< float > s_soft_a, s_soft_b;
static std::vector< unsigned int > s_soft_px;

static int soft_radii( const float sigma, int r[ 3 ] )
{
	const float ideal = std::sqrt( 4.f * sigma * sigma + 1.f );
	int wl            = static_cast< int >( std::floor( ideal ) );
	if ( wl % 2 == 0 )
		--wl;

	const int m = static_cast< int >( std::round( ( 12.f * sigma * sigma - 3.f * wl * wl - 12.f * wl - 9.f ) / ( -4.f * wl - 4.f ) ) );
	for ( int i = 0; i < 3; ++i )
		r[ i ] = ( ( i < m ? wl : wl + 2 ) - 1 ) / 2;

	return r[ 0 ] + r[ 1 ] + r[ 2 ];
}

static void box_pass( const float* src, float* dst, const int count, const int n, const int step, const int line_step, const int r )
{
	const float inv = 1.f / static_cast< float >( 2 * r + 1 );

	for ( int l = 0; l < count; ++l ) {
		const float* s = src + static_cast< std::size_t >( l ) * line_step;
		float* d       = dst + static_cast< std::size_t >( l ) * line_step;

		float acc = 0.f;
		for ( int i = 0; i < r && i < n; ++i )
			acc += s[ i * step ];

		for ( int i = 0; i < n; ++i ) {
			if ( i + r < n )
				acc += s[ ( i + r ) * step ];
			d[ i * step ] = acc * inv;
			if ( i - r >= 0 )
				acc -= s[ ( i - r ) * step ];
		}
	}
}

static void soft_image( ImDrawList* dl, const frame_tex_t& tex, const ImVec2 org, const ImU32 color )
{
	const float d = static_cast< float >( tex.m_dim );
	dl->AddImage( static_cast< ImTextureID >( tex.m_srv ), org, ImVec2( org.x + tex.m_w, org.y + tex.m_h ), ImVec2( 0.f, 0.f ),
	              ImVec2( tex.m_w / d, tex.m_h / d ), color );
}

static bool soft_draw( ImDrawList* dl, const int bw, const int bh, const ImVec2 org, const ImU32 color, const int r[ 3 ], const std::uint64_t key,
                       const int passes = 1 )
{
	const std::size_t n = static_cast< std::size_t >( bw ) * bh;
	s_soft_b.resize( n );

	float *a = s_soft_a.data( ), *b = s_soft_b.data( );
	for ( int i = 0; i < 3; ++i ) {
		box_pass( a, b, bh, bw, 1, bw, r[ i ] );
		std::swap( a, b );
	}
	for ( int i = 0; i < 3; ++i ) {
		box_pass( a, b, bw, bh, bw, 1, r[ i ] );
		std::swap( a, b );
	}

	s_soft_px.resize( n );
	for ( std::size_t i = 0; i < n; ++i )
		s_soft_px[ i ] = ( static_cast< unsigned int >( std::clamp( a[ i ], 0.f, 1.f ) * 255.f + 0.5f ) << 24 ) | 0x00FFFFFFu;

	const char* stage = nullptr;
	HRESULT hr        = S_OK;
	const frame_tex_t* const tex = frame_tex_upload( s_soft_px.data( ), bw, bh, key, stage, hr );
	if ( !tex )
		return false;

	for ( int i = 0; i < passes; ++i )
		soft_image( dl, *tex, org, color );
	return true;
}

static bool soft_text( ImDrawList* dl, ImFont* font, const float fs, const ImVec2 pos, const char* text, const ImU32 color, const float blur,
                       const int passes = 1 )
{
	int r[ 3 ];
	const int pad = soft_radii( blur * 0.5f, r );
	if ( pad <= 0 || !font->ContainerAtlas || !font->ContainerAtlas->TexPixelsAlpha8 )
		return false;

	if ( !( color & IM_COL32_A_MASK ) )
		return true;

	const ImVec2 size = font->CalcTextSizeA( fs, FLT_MAX, 0.f, text );
	const int margin  = pad + 1 + static_cast< int >( std::ceil( fs * 0.125f ) );
	const int x0 = static_cast< int >( std::floor( pos.x ) ) - margin, y0 = static_cast< int >( std::floor( pos.y ) ) - margin;
	const int bw = static_cast< int >( std::ceil( pos.x + size.x ) ) + margin - x0;
	const int bh = static_cast< int >( std::ceil( pos.y + size.y ) ) + margin - y0;
	if ( bw > 1024 || bh > 1024 )
		return false;

	std::uint64_t key = 0xCBF29CE484222325ull;
	const auto mix    = [ & ]( const void* data, const std::size_t bytes ) {
        for ( std::size_t i = 0; i < bytes; ++i )
            key = ( key ^ static_cast< const unsigned char* >( data )[ i ] ) * 0x100000001B3ull;
	};
	const float frac[ 2 ]  = { pos.x - std::floor( pos.x ), pos.y - std::floor( pos.y ) };
	const void* atlas[ 2 ] = { font->ContainerAtlas, font->ContainerAtlas->TexID };
	mix( text, std::strlen( text ) + 1 );
	mix( atlas, sizeof( atlas ) );
	mix( &fs, sizeof( fs ) );
	mix( &size.x, sizeof( size.x ) );
	mix( &blur, sizeof( blur ) );
	mix( frac, sizeof( frac ) );

	const ImVec2 org( static_cast< float >( x0 ), static_cast< float >( y0 ) );
	if ( const frame_tex_t* const hit = frame_tex_cached( key ) ) {
		for ( int i = 0; i < passes; ++i )
			soft_image( dl, *hit, org, color );
		return true;
	}

	const std::size_t n = static_cast< std::size_t >( bw ) * bh;
	s_soft_cov.assign( n, 0 );
	if ( !mig::BlitLabel( s_soft_cov.data( ), bw, bh, org, font, fs, text, pos ) )
		return false;

	s_soft_a.resize( n );
	for ( std::size_t i = 0; i < n; ++i )
		s_soft_a[ i ] = s_soft_cov[ i ] / 255.f;

	return soft_draw( dl, bw, bh, org, color, r, key, passes );
}

static bool soft_picture( ImDrawList* dl, const unsigned int* px, const int w, const int h, const ImVec2 at, const ImU32 color, const float blur )
{
	int r[ 3 ];
	const int border = soft_radii( blur * 0.5f, r ) + 1;
	if ( border <= 1 )
		return false;

	const int bw = w + 2 * border, bh = h + 2 * border;
	s_soft_a.assign( static_cast< std::size_t >( bw ) * bh, 0.f );
	for ( int y = 0; y < h; ++y )
		for ( int x = 0; x < w; ++x )
			s_soft_a[ static_cast< std::size_t >( y + border ) * bw + x + border ] = ( px[ static_cast< std::size_t >( y ) * w + x ] >> 24 ) / 255.f;

	return soft_draw( dl, bw, bh, ImVec2( at.x - border, at.y - border ), color, r, 0 );
}

template < class F >
static void ring_each( const int px, F&& f )
{
	for ( int dy = -px; dy <= px; ++dy )
		for ( int dx = -px; dx <= px; ++dx )
			if ( ( dx || dy ) && dx * dx + dy * dy <= px * px + px )
				f( static_cast< float >( dx ), static_cast< float >( dy ) );
}

/* blur 0 = hard 1px shadow; blur > 0 = soft copy. fs = draw size ( font size x the indicator's scale ) */
static void push_label( ImFont* font, const float fs, const ImVec2& pos, const std::string& text, const ImU32 color, const ImU32 shadow_color,
                        const shadow_opts_t& shadow, ImU32 outline_color = 0u )
{
	if ( shadow.m_outline && !outline_color )
		outline_color = shadow_u32( shadow.m_outline_color, static_cast< float >( ( color >> IM_COL32_A_SHIFT ) & 0xFFu ) / 255.f );

	const bool ring = shadow.m_outline && ( outline_color & IM_COL32_A_MASK );
	const bool drop = shadow.m_on;
	if ( !ring && ( !drop || ( shadow.m_blur <= 0.f && shadow.m_off_x == 1.f && shadow.m_off_y == 1.f ) ) ) {
		s_q.emplace_back( [ = ]( ImDrawList* dl ) { plain_text( dl, font, pos, text, color, shadow_color, drop ? text_flag_dropshadow : text_flag_none, fs ); } );
		return;
	}

	const float blur = drop ? shadow.m_blur : 0.f;
	const ImVec2 off( shadow.m_off_x, shadow.m_off_y );
	const int ring_px = ring ? shadow.m_outline_px : 0;
	s_q.emplace_back( [ = ]( ImDrawList* dl ) {
		if ( !font )
			return;

		const float size = fs > 0.f ? fs : font->FontSize;
		const ImVec2 sp( std::floor( pos.x ) + off.x, std::floor( pos.y ) + off.y );
		const bool soft = drop && blur > 0.f && soft_text( dl, font, size, sp, text.c_str( ), shadow_color, blur );

		dl->PushTextureID( font->ContainerAtlas->TexID );
		if ( drop && !soft )
			dl->AddText( font, size, ImVec2( pos.x + off.x, pos.y + off.y ), shadow_color, text.c_str( ) );
		ring_each( ring_px, [ & ]( const float dx, const float dy ) { dl->AddText( font, size, ImVec2( pos.x + dx, pos.y + dy ), outline_color, text.c_str( ) ); } );
		dl->AddText( font, size, ImVec2( pos.x, pos.y ), color, text.c_str( ) );
		dl->PopTextureID( );
	} );
}

constexpr float k_kami_ghost_life = 0.5f;

static float kami_rate( float dt )
{
	if ( dt <= 0.f || dt > 0.1f )
		dt = 0.016f;
	return 1.f - std::exp( -12.f * dt );
}

static void kami_ghost_draw( ImFont* font, const float fs, const std::string& text, const ImVec2& at, const float age, const float rise )
{
	const float t = std::clamp( age / k_kami_ghost_life, 0.f, 1.f );
	push_label( font, fs, ImVec2( at.x, at.y - rise * t ), text, GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color ).get_u32( 1.f - t ), 0u,
	            { false, 0.f } );
}

static bool draw_mitosis( ImDrawList* dl, ImFont* font, const float fs, const mig::Tag* tags, const int n, const bool axis_x, const ImU32 tint,
                          const ImU32 shadow_tint, const float blur, const ImVec2 off )
{
	static mig::Work s_wk;
	static unsigned s_noted = 0;
	const auto first        = [ & ]( const unsigned bit ) {
        const bool f = !( s_noted & bit );
        s_noted |= bit;
        return f;
	};

	ImFontAtlas* atlas = font ? font->ContainerAtlas : nullptr;
	if ( !atlas || !atlas->TexPixelsAlpha8 ) {
		if ( first( 1 ) )
			MESSAGE_INFO( "[f_indicators] mitosis: text fallback -- no atlas CPU pixels (atlas %p)", static_cast< void* >( atlas ) );
		return false;
	}

	int ox = 0, oy = 0, w = 0, h = 0;
	if ( !mig::Render( tags, n, font, fs, axis_x, s_wk, ox, oy, w, h ) ) {
		if ( first( 2 ) )
			MESSAGE_INFO( "[f_indicators] mitosis: text fallback -- Render refused (%d tags, box %dx%d, fs %.1f)", n, w, h, fs );
		return false;
	}

	const char* stage = nullptr;
	HRESULT hr        = S_OK;
	const frame_tex_t* const tex = frame_tex_upload( s_wk.px.data( ), w, h, 0, stage, hr );
	if ( !tex ) {
		if ( first( 4 ) )
			MESSAGE_INFO( "[f_indicators] mitosis: text fallback -- texture %dx%d %s (hr 0x%08X)", w, h, stage, static_cast< unsigned long >( hr ) );
		return false;
	}

	if ( first( 16 ) )
		MESSAGE_INFO( "[f_indicators] mitosis: drawing (%d tags, box %dx%d at %d,%d, tex %dx%d dynamic)", n, w, h, ox, oy, tex->m_dim, tex->m_dim );

	const ImTextureID id = static_cast< ImTextureID >( tex->m_srv );
	const ImVec2 p0( static_cast< float >( ox ), static_cast< float >( oy ) ), p1( static_cast< float >( ox + w ), static_cast< float >( oy + h ) );
	const ImVec2 uv1( static_cast< float >( w ) / tex->m_dim, static_cast< float >( h ) / tex->m_dim );

	if ( shadow_tint & IM_COL32_A_MASK ) {
		const ImVec2 s0( p0.x + off.x, p0.y + off.y );
		if ( !( blur > 0.f && soft_picture( dl, s_wk.px.data( ), w, h, s0, shadow_tint, blur ) ) )
			dl->AddImage( id, s0, ImVec2( p1.x + off.x, p1.y + off.y ), ImVec2( 0.f, 0.f ), uv1, shadow_tint );
	}
	dl->AddImage( id, p0, p1, ImVec2( 0.f, 0.f ), uv1, tint );
	return true;
}

static void scale_verts( ImDrawList* dl, const int vtx0, const ImVec2 piv, const float sx, const float sy )
{
	ImDrawVert* v   = dl->VtxBuffer.Data + vtx0;
	ImDrawVert* end = dl->VtxBuffer.Data + dl->VtxBuffer.Size;

	for ( ; v < end; ++v ) {
		v->pos.x = piv.x + ( v->pos.x - piv.x ) * sx;
		v->pos.y = piv.y + ( v->pos.y - piv.y ) * sy;
	}
}

static void draw_mito_frame( ImDrawList* dl, const mito_frame_t& f )
{
	ImFont* const font = f.m_font;
	if ( !font )
		return;

	const float fs = f.m_fs;
	const int n    = f.m_n;

	mig::Tag tags[ label_max ];
	int map[ label_max ]{ };
	int nt           = 0;
	unsigned tint_a  = 0;
	unsigned shade_a = 0;

	for ( int i = 0; i < n; ++i )
		if ( f.m_in[ i ] )
			map[ i ] = nt++;

	for ( int i = 0; i < n; ++i ) {
		if ( !f.m_in[ i ] )
			continue;

		const mito_ent_t& e = f.m_ents[ i ];
		mig::Tag& t         = tags[ map[ i ] ];
		t.text              = e.m_text;
		t.pos               = e.m_pos;
		t.size              = e.m_size;
		t.raw               = e.m_raw;
		t.col[ 0 ]          = e.m_rgb[ 0 ];
		t.col[ 1 ]          = e.m_rgb[ 1 ];
		t.col[ 2 ]          = e.m_rgb[ 2 ];
		t.parent            = f.m_parent[ i ] >= 0 ? map[ f.m_parent[ i ] ] : f.m_parent[ i ];
		t.font              = e.m_font;
		t.fs                = e.m_fs;

		tint_a  = std::max( tint_a, ( e.m_col >> IM_COL32_A_SHIFT ) & 0xFFu );
		shade_a = std::max( shade_a, ( e.m_shadow >> IM_COL32_A_SHIFT ) & 0xFFu );
	}

	bool imaged[ label_max ]{ };
	if ( nt && !f.m_squash &&
	     draw_mitosis( dl, font, fs, tags, nt, f.m_axis_x, IM_COL32( 255, 255, 255, tint_a ), IM_COL32( 0, 0, 0, shade_a ), f.m_blur, f.m_off ) )
		for ( int i = 0; i < n; ++i )
			imaged[ i ] = f.m_in[ i ];

	for ( int i = 0; i < n; ++i ) {
		const mito_ent_t& e = f.m_ents[ i ];
		if ( imaged[ i ] || e.m_raw <= 0.001f )
			continue;

		ImFont* const ef = e.m_font;
		const float efs  = e.m_fs;

		const int vs    = dl->VtxBuffer.Size;
		const ImVec2 sp = ImVec2( e.m_pos.x + f.m_off.x, e.m_pos.y + f.m_off.y );
		const bool hard = ( e.m_shadow & IM_COL32_A_MASK ) && !( f.m_blur > 0.f && soft_text( dl, ef, efs, sp, e.m_text, e.m_shadow, f.m_blur ) );

		dl->PushTextureID( ef->ContainerAtlas->TexID );
		const int v0 = dl->VtxBuffer.Size;
		if ( hard )
			dl->AddText( ef, efs, sp, e.m_shadow, e.m_text );
		if ( e.m_outline & IM_COL32_A_MASK )
			ring_each( f.m_ring_px, [ & ]( const float dx, const float dy ) { dl->AddText( ef, efs, ImVec2( e.m_pos.x + dx, e.m_pos.y + dy ), e.m_outline, e.m_text ); } );
		dl->AddText( ef, efs, e.m_pos, e.m_col, e.m_text );
		mig::SubPixelText( dl, v0, e.m_pos, ef );
		if ( e.m_sx != 1.f || e.m_sy != 1.f )
			scale_verts( dl, vs, e.m_piv, e.m_sx, e.m_sy );
		dl->PopTextureID( );
	}
}

constexpr float k_squash_stretch = 0.35f;
constexpr float k_squash_recoil  = 0.12f;

static void mito_squash( mito_frame_t& f )
{
	constexpr float pi = 3.14159265f;
	const bool ax      = f.m_axis_x;

	ImVec2 ctr[ label_max ];
	for ( int i = 0; i < f.m_n; ++i )
		ctr[ i ] = ImVec2( f.m_ents[ i ].m_pos.x + f.m_ents[ i ].m_size.x * 0.5f, f.m_ents[ i ].m_pos.y + f.m_ents[ i ].m_fs * 0.5f );

	for ( int i = 0; i < f.m_n; ++i ) {
		const int par = f.m_parent[ i ];
		if ( par == -2 )
			continue;

		mito_ent_t& e = f.m_ents[ i ];
		const float t = mig::Sat( e.m_raw );
		const float g = std::max( mig::EaseOut( t ), 0.f );
		const float s = 1.f + k_squash_stretch * std::sin( pi * t );
		ImVec2 c      = ctr[ i ];

		if ( par >= 0 ) {
			const float k = 1.f - ( 1.f - t ) * ( 1.f - t ) * ( 1.f - t );
			c             = ImVec2( ctr[ par ].x + ( ctr[ i ].x - ctr[ par ].x ) * k, ctr[ par ].y + ( ctr[ i ].y - ctr[ par ].y ) * k );
			e.m_pos.x += c.x - ctr[ i ].x;
			e.m_pos.y += c.y - ctr[ i ].y;

			mito_ent_t& p = f.m_ents[ par ];
			if ( f.m_parent[ par ] == -2 ) {
				const float r    = 1.f + k_squash_recoil * std::sin( pi * t );
				const float pc   = ax ? ctr[ par ].x : ctr[ par ].y;
				const float oc   = ax ? ctr[ i ].x : ctr[ i ].y;
				const float half = ax ? p.m_size.x * 0.5f : p.m_fs * 0.5f;
				const float piv  = pc - ( oc >= pc ? half : -half );
				p.m_piv          = ax ? ImVec2( piv, ctr[ par ].y ) : ImVec2( ctr[ par ].x, piv );
				p.m_sx           = ax ? r : 1.f / r;
				p.m_sy           = ax ? 1.f / r : r;
			}
		}

		e.m_piv = c;
		e.m_sx  = ax ? g * s : g / s;
		e.m_sy  = ax ? g / s : g * s;
	}
}

static void mitosis_queue( const std::shared_ptr< mito_frame_t >& frame )
{
	mito_frame_t& f = *frame;
	const int n     = f.m_n;
	if ( n <= 0 )
		return;

	const float fs    = f.m_fs;
	mito_ent_t* ents  = f.m_ents;
	const auto centre = [ & ]( const int i ) { return ImVec2( ents[ i ].m_pos.x + ents[ i ].m_size.x * 0.5f, ents[ i ].m_pos.y + ents[ i ].m_fs * 0.5f ); };

	float raw[ label_max ];
	for ( int i = 0; i < n; ++i ) {
		raw[ i ]    = ents[ i ].m_raw;
		f.m_in[ i ] = false;
	}

	for ( int i = 0; i < n; ++i ) {
		f.m_parent[ i ] = -2;
		if ( raw[ i ] >= 0.995f )
			continue;

		const int par   = mig::PickParent( raw, n, i );
		f.m_parent[ i ] = par;

		if ( par == -1 ) {
			ents[ i ].m_piv = centre( i );
			ents[ i ].m_sx = ents[ i ].m_sy = mig::PopAt( raw[ i ] );
			f.m_in[ i ]                     = raw[ i ] > 0.001f;
			continue;
		}

		f.m_in[ i ] = f.m_in[ par ] = true;

		for ( const int k : { i, par } ) {
			const ImVec2 c = centre( k ), o = centre( k == i ? par : i );
			mito_ent_t& e  = ents[ k ];

			if ( f.m_axis_x ) {
				const miw::Warp w = miw::SplitWarp( c.x, e.m_size.x * 0.5f, o.x, raw[ i ] );
				e.m_piv           = ImVec2( w.piv, c.y );
				e.m_sx            = w.sa;
				e.m_sy            = w.sp;
			} else {
				const miw::Warp w = miw::SplitWarp( c.y, e.m_fs * 0.5f, o.y, raw[ i ] );
				e.m_piv           = ImVec2( c.x, w.piv );
				e.m_sy            = w.sa;
				e.m_sx            = w.sp;
			}
		}
	}

	if ( f.m_squash )
		mito_squash( f );

	static bool s_was_moving[ 2 ]{ };
	bool moving = false;
	for ( int i = 0; i < n; ++i )
		moving |= f.m_parent[ i ] != -2;
	if ( moving && !s_was_moving[ f.m_axis_x ] )
		for ( int i = 0; i < n; ++i )
			if ( f.m_parent[ i ] != -2 )
				n_indicators::dbg( "[mito] %s start n=%d i=%d '%s' par=%d raw=%.2f pos=%.1f,%.1f size=%.1fx%.1f fs=%.1f", f.m_axis_x ? "row" : "stack", n, i,
				                   ents[ i ].m_text, f.m_parent[ i ], raw[ i ], ents[ i ].m_pos.x, ents[ i ].m_pos.y, ents[ i ].m_size.x, ents[ i ].m_size.y, fs );
	s_was_moving[ f.m_axis_x ] = moving;

	s_q.emplace_back( [ frame ]( ImDrawList* dl ) { draw_mito_frame( dl, *frame ); } );
}

static void mito_add_ent( mito_frame_t& f, const char* text, const ImU32 col, const ImU32 shadow, const float r, const float g, const float b, const float raw,
                          const float anim, ImFont* const font = nullptr, const float fs = 0.f, const ImU32 outline = 0u )
{
	if ( f.m_n >= label_max )
		return;

	mito_ent_t& e = f.m_ents[ f.m_n++ ];
	std::snprintf( e.m_text, sizeof( e.m_text ), "%s", text );
	e.m_col      = col;
	e.m_shadow   = shadow;
	e.m_outline  = outline;
	e.m_raw      = raw;
	e.m_anim     = anim;
	e.m_font     = font ? font : f.m_font;
	e.m_fs       = font ? fs : f.m_fs;
	e.m_size     = e.m_font->CalcTextSizeA( e.m_fs, FLT_MAX, 0.f, e.m_text );
	e.m_rgb[ 0 ] = r;
	e.m_rgb[ 1 ] = g;
	e.m_rgb[ 2 ] = b;
	e.m_piv      = ImVec2( 0.f, 0.f );
	e.m_sx = e.m_sy = 1.f;
}

static void mito_layout_row( mito_frame_t& f, const float spacing_raw, const float y_raw )
{
	const auto even     = []( const float v ) { return 2.f * std::ceil( v * 0.5f ); };
	const float spacing = even( spacing_raw );

	float total = 0.f;
	for ( int i = 0; i < f.m_n; ++i ) {
		if ( i )
			total += spacing * f.m_ents[ i ].m_anim;
		total += even( f.m_ents[ i ].m_size.x ) * f.m_ents[ i ].m_anim;
	}

	const float y = std::floor( y_raw );
	float x       = std::floor( g_ctx.m_width * 0.5f ) - total * 0.5f;

	for ( int i = 0; i < f.m_n; ++i ) {
		mito_ent_t& e = f.m_ents[ i ];
		if ( i )
			x += spacing * e.m_anim;

		const float w    = even( e.m_size.x );
		const float slot = w * e.m_anim;
		e.m_pos          = ImVec2( x + ( slot - w ) * 0.5f + std::floor( ( w - e.m_size.x ) * 0.5f ), y );
		x += slot;
	}
}

struct key_particle_t {
	float m_x, m_y, m_vx, m_vy;
	float m_life, m_max_life;
	float m_radius;
	float m_spin;
	ImVec4 m_color;
};

constexpr float k_part_gap       = 0.25f;
constexpr std::size_t k_part_max = 600;

static std::vector< key_particle_t > s_key_particles;
static bool s_part_was[ label_max ]{ };
static bool s_part_want[ label_max ]{ };
static float s_part_want_at[ label_max ]{ };
static float s_part_last[ label_max ]{ };
static bool s_part_seen[ label_max ]{ };
static ImVec2 s_part_at[ label_max ]{ };
static ImVec2 s_part_top[ label_max ]{ };

static bool s_glow_on[ label_max ]{ };
static float s_glow_born[ label_max ]{ };
static std::string s_glow_text[ label_max ];
static ImFont* s_glow_font     = nullptr;
static float s_glow_fs         = 0.f;
static std::size_t s_glow_slot = 0;

static float part_rand( const float lo, const float hi )
{
	static std::mt19937 gen( std::random_device{ }( ) );
	return std::uniform_real_distribution< float >( lo, hi )( gen );
}

static void part_mark( const int id, const float x, const float y, const ImVec2& size )
{
	s_part_seen[ id ] = true;
	s_part_at[ id ]   = ImVec2( x + size.x * 0.5f, y + size.y * 0.5f );
	s_part_top[ id ]  = ImVec2( x, y );
}

/* performed count from own detections ( snapshot ), -1 = no physical detect: the label's success edge bursts */
static int part_fired( const int id )
{
	return s_snap ? s_snap->m_fired[ id ] : -1;
}
static int s_part_fired[ label_max ]{ };

static void part_track( const std::vector< key_pending_t >& pending, const float real )
{
	const float cooldown = std::clamp( GET_VARIABLE( g_variables.m_key_indicators_particle_cooldown, float ), 0.f, 5.f );
	const bool particles = GET_VARIABLE( g_variables.m_key_indicators_particles, bool );
	const bool glow      = GET_VARIABLE( g_variables.m_key_indicators_glow, bool );

	bool fired[ label_max ]{ };
	for ( int id = 0; id < label_max; ++id ) {
		const int n        = part_fired( id );
		fired[ id ]        = n >= 0 && n != s_part_fired[ id ];
		s_part_fired[ id ] = n;
	}

	bool listed[ label_max ]{ };
	for ( const auto& p : pending ) {
		const int id = p.m_id;
		listed[ id ] = true;

		const bool phys = s_part_fired[ id ] >= 0;
		const bool hit  = p.m_detect && p.m_active && ( phys ? fired[ id ] : p.m_success );
		if ( hit && ( phys || !s_part_was[ id ] ) ) {
			if ( glow ) {
				s_glow_on[ id ]   = true;
				s_glow_born[ id ] = real;
				s_glow_text[ id ] = p.m_text;
			}
			if ( particles && ( real - s_part_last[ id ] >= cooldown || real < s_part_last[ id ] ) ) {
				s_part_want[ id ]    = true;
				s_part_want_at[ id ] = real;
				s_part_last[ id ]    = real;
			}
		}
		s_part_was[ id ] = hit;
	}

	for ( int id = 0; id < label_max; ++id )
		if ( !listed[ id ] )
			s_part_was[ id ] = s_part_want[ id ] = s_glow_on[ id ] = false;
}

static void key_glow( const float real )
{
	const c_color tint = GET_VARIABLE( g_variables.m_key_indicators_glow_color, c_color );
	const float blur   = std::clamp( GET_VARIABLE( g_variables.m_key_indicators_glow_blur, float ), 1.f, 40.f );
	const int passes   = std::clamp( GET_VARIABLE( g_variables.m_key_indicators_glow_strength, int ), 1, 4 );
	const float life   = std::clamp( GET_VARIABLE( g_variables.m_key_indicators_glow_life, float ), 0.05f, 10.f );
	ImFont* const font = s_glow_font;
	const float fs     = s_glow_fs;

	std::vector< std::function< void( ImDrawList* ) > > glows;
	for ( int id = 0; id < label_max; ++id ) {
		if ( !s_glow_on[ id ] )
			continue;

		const float age = real - s_glow_born[ id ];
		if ( age < 0.f || age > life || !font ) {
			s_glow_on[ id ] = false;
			continue;
		}
		if ( !s_part_seen[ id ] )
			continue;

		const float t          = 1.f - age / life;
		const ImU32 color      = tint.get_u32( t * t );
		const ImVec2 pos       = ImVec2( std::floor( s_part_top[ id ].x ), std::floor( s_part_top[ id ].y ) );
		const std::string text = s_glow_text[ id ];
		glows.emplace_back( [ = ]( ImDrawList* dl ) { soft_text( dl, font, fs > 0.f ? fs : font->FontSize, pos, text.c_str( ), color, blur, passes ); } );
	}

	s_q.insert( s_q.begin( ) + static_cast< std::ptrdiff_t >( std::min( s_glow_slot, s_q.size( ) ) ), std::make_move_iterator( glows.begin( ) ),
	            std::make_move_iterator( glows.end( ) ) );
}

static void part_burst( const ImVec2& at )
{
	const int amount    = std::clamp( GET_VARIABLE( g_variables.m_key_indicators_particle_amount, int ), 1, 60 );
	const float size    = GET_VARIABLE( g_variables.m_key_indicators_particle_size, float );
	const float speed   = GET_VARIABLE( g_variables.m_key_indicators_particle_speed, float );
	const bool random   = GET_VARIABLE( g_variables.m_key_indicators_particle_random, bool );
	const float life    = std::clamp( GET_VARIABLE( g_variables.m_key_indicators_particle_life, float ), 0.05f, 10.f );
	const ImVec4 picked = GET_VARIABLE( g_variables.m_key_indicators_particle_color, c_color ).get_vec4( );

	const std::size_t over = s_key_particles.size( ) + static_cast< std::size_t >( amount );
	if ( over > k_part_max )
		s_key_particles.erase( s_key_particles.begin( ), s_key_particles.begin( ) + static_cast< std::ptrdiff_t >( over - k_part_max ) );

	for ( int i = 0; i < amount; ++i ) {
		key_particle_t p;
		const float ang = part_rand( 0.f, 6.2831853f );
		const float mag = speed * part_rand( 0.45f, 1.f );
		p.m_x           = at.x;
		p.m_y           = at.y;
		p.m_vx          = std::cos( ang ) * mag;
		p.m_vy          = std::sin( ang ) * mag;
		p.m_life = p.m_max_life = life * part_rand( 0.7f, 1.f );
		p.m_radius              = std::max( 1.f, size * part_rand( 0.7f, 1.3f ) );
		p.m_spin                = part_rand( 0.f, 1.f );

		if ( random ) {
			p.m_color = ImVec4( 0.f, 0.f, 0.f, 1.f );
			ImGui::ColorConvertHSVtoRGB( part_rand( 0.f, 1.f ), part_rand( 0.6f, 0.9f ), 1.f, p.m_color.x, p.m_color.y, p.m_color.z );
		} else
			p.m_color = picked;

		s_key_particles.push_back( p );
	}
}

static void key_particles( )
{
	const bool enabled = GET_VARIABLE( g_variables.m_key_indicators_enable, bool );
	if ( !enabled || !GET_VARIABLE( g_variables.m_key_indicators_glow, bool ) )
		std::fill( std::begin( s_glow_on ), std::end( s_glow_on ), false );

	if ( !enabled || ( !GET_VARIABLE( g_variables.m_key_indicators_particles, bool ) && !GET_VARIABLE( g_variables.m_key_indicators_glow, bool ) ) ) {
		s_key_particles.clear( );
		std::fill( std::begin( s_part_was ), std::end( s_part_was ), false );
		std::fill( std::begin( s_part_want ), std::end( s_part_want ), false );
		std::fill( std::begin( s_part_seen ), std::end( s_part_seen ), false );
		for ( int id = 0; id < label_max; ++id )
			s_part_fired[ id ] = part_fired( id );
		return;
	}

	const float real = real_time( );
	key_glow( real );
	if ( !GET_VARIABLE( g_variables.m_key_indicators_particles, bool ) ) {
		s_key_particles.clear( );
		std::fill( std::begin( s_part_want ), std::end( s_part_want ), false );
		std::fill( std::begin( s_part_seen ), std::end( s_part_seen ), false );
		return;
	}

	for ( int id = 0; id < label_max; ++id ) {
		if ( !s_part_want[ id ] )
			continue;

		const float age = real - s_part_want_at[ id ];
		if ( s_part_seen[ id ] && age >= 0.f && age <= k_part_gap )
			part_burst( s_part_at[ id ] );
		if ( s_part_seen[ id ] || age < 0.f || age > k_part_gap )
			s_part_want[ id ] = false;
	}
	std::fill( std::begin( s_part_seen ), std::end( s_part_seen ), false );

	const float dt      = std::min( ImGui::GetIO( ).DeltaTime, 0.1f );
	const float gravity = GET_VARIABLE( g_variables.m_key_indicators_particle_gravity, float );
	const int shape     = std::clamp( GET_VARIABLE( g_variables.m_key_indicators_particle_shape, int ), 0, n_particle_shape::k_last );

	struct shaped_t {
		ImVec2 m_at;
		float m_radius, m_spin;
		ImU32 m_color;
	};
	std::vector< shaped_t > shaped;

	std::size_t live = 0;
	for ( auto& p : s_key_particles ) {
		p.m_life -= dt;
		if ( p.m_life <= 0.f )
			continue;

		p.m_vy += gravity * dt;
		p.m_x += p.m_vx * dt;
		p.m_y += p.m_vy * dt;

		ImVec4 c = p.m_color;
		c.w *= std::clamp( p.m_life / p.m_max_life, 0.f, 1.f );
		const ImU32 color = ImGui::ColorConvertFloat4ToU32( c );
		if ( shape )
			shaped.push_back( { ImVec2( p.m_x, p.m_y ), p.m_radius * n_particle_shape::k_scale, p.m_spin, color } );
		else {
			const ImVec2 at( p.m_x, p.m_y );
			const float radius = p.m_radius;
			s_q.emplace_back( [ = ]( ImDrawList* dl ) { dl->AddCircleFilled( at, radius, color, 0 ); } );
		}
		s_key_particles[ live++ ] = p;
	}
	s_key_particles.resize( live );

	if ( !shaped.empty( ) )
		s_q.emplace_back( [ shape, shaped = std::move( shaped ) ]( ImDrawList* dl ) {
			for ( const shaped_t& s : shaped )
				n_particle_shape::fill( dl, s.m_at, s.m_radius, s.m_spin, s.m_color, shape );
		} );
}

struct smooth_tag_t {
	int m_id           = 0;
	std::string m_text = { };
	ImVec2 m_size      = { };
	bool m_has_detect  = false;
	bool m_predicted   = false;

	float m_opacity = 0.f, m_target_opacity = 1.f;
	float m_x = 0.f, m_target_x = 0.f, m_spawn_x = 0.f;
	float m_y = 0.f, m_target_y = 0.f;
	float m_spawn_y = 0.f;
	bool m_removing = false;
	bool m_fresh    = false;
	float m_angle   = 0.f;

	float m_detect = 0.f, m_target_detect = 0.f;
	float m_appear_until = 0.f, m_detect_hold_until = 0.f;
};

static std::vector< smooth_tag_t > s_smooth_tags;
static float s_smooth_clock = 0.f;

constexpr float k_smooth_opacity_in = 22.f, k_smooth_opacity_out = 23.5f, k_smooth_position = 9.5f, k_smooth_appear_delay = 0.f;
constexpr float k_smooth_spawn_base = 900.f, k_smooth_spawn_step = 25.f;
constexpr float k_smooth_spawn_drop = 60.f;
constexpr float k_smooth_center     = 13.f;

static float smooth_spawn_x( const std::size_t active )
{
	const float W     = g_ctx.m_width;
	const float scale = W > 0.f ? W / 1920.f : 1.f;
	return W - ( k_smooth_spawn_base - k_smooth_spawn_step * static_cast< float >( active > 1 ? active - 2 : 0 ) ) * scale;
}

struct slide_dir_t {
	int m_side    = smooth_origin_right;
	bool m_axis_y = false;
	float m_cos = 1.f, m_sin = 0.f;
	float m_ux = 1.f, m_uy = 0.f;
};

static slide_dir_t slide_dir( const int origin, const int fallback, const float angle )
{
	slide_dir_t d{ };
	d.m_side         = origin >= smooth_origin_right && origin <= smooth_origin_top ? origin : fallback;
	d.m_axis_y       = d.m_side == smooth_origin_bottom || d.m_side == smooth_origin_top;
	const float a    = deg2rad( std::isfinite( angle ) ? std::clamp( angle, -90.f, 90.f ) : 0.f );
	d.m_cos          = std::fabs( std::cos( a ) ) < 1e-4f ? 0.f : std::cos( a );
	d.m_sin          = std::fabs( std::sin( a ) ) < 1e-4f ? 0.f : std::sin( a );
	const float sign = d.m_side == smooth_origin_left || d.m_side == smooth_origin_top ? -1.f : 1.f;
	d.m_ux           = d.m_axis_y ? d.m_sin : sign * d.m_cos;
	d.m_uy           = d.m_axis_y ? sign * d.m_cos : d.m_sin;
	return d;
}

static ImVec2 slide_from( const slide_dir_t& d, const float tx, const float ty, const float primary )
{
	const float run    = primary - ( d.m_axis_y ? ty : tx );
	const float along  = run * d.m_cos;
	const float across = std::fabs( run ) * d.m_sin;
	return d.m_axis_y ? ImVec2( tx + across, ty + along ) : ImVec2( tx + along, ty + across );
}

static float slide_spawn_x( const slide_dir_t& d, const float right_x, const float w )
{
	return d.m_side == smooth_origin_left ? g_ctx.m_width - right_x - w : right_x;
}

static float slide_roll( const float a )
{
	const float m = std::isfinite( a ) ? std::min( std::fabs( a ), 90.f ) : 0.f;
	return m > 0.f ? part_rand( -m, m ) : 0.f;
}

static float key_slide_roll( )
{
	return GET_VARIABLE( g_variables.m_key_indicators_smooth_random_angle, bool ) ? slide_roll( GET_VARIABLE( g_variables.m_key_indicators_smooth_angle, float ) )
	                                                                              : 0.f;
}

static slide_dir_t key_slide_dir( const int fallback, const float rolled )
{
	return slide_dir( GET_VARIABLE( g_variables.m_key_indicators_smooth_origin, int ), fallback,
	                  GET_VARIABLE( g_variables.m_key_indicators_smooth_random_angle, bool ) ? rolled
	                                                                                        : GET_VARIABLE( g_variables.m_key_indicators_smooth_angle, float ) );
}

static ImVec2 drive_by_exit( const ImVec2& back, const float tx, const float ty )
{
	return ImVec2( 2.f * tx - back.x, 2.f * ty - back.y );
}

static slide_dir_t drive_by_dir( slide_dir_t d )
{
	d.m_ux = -d.m_ux;
	d.m_uy = -d.m_uy;
	return d;
}

static bool key_drive_by( )
{
	return GET_VARIABLE( g_variables.m_key_indicators_smooth_drive_by, bool );
}

static slide_dir_t key_exit_dir( const int fallback, const float rolled )
{
	const slide_dir_t d = key_slide_dir( fallback, rolled );
	return key_drive_by( ) ? drive_by_dir( d ) : d;
}

static float slide_run_x( const slide_dir_t& d, const float right_x, const float tx )
{
	return d.m_side == smooth_origin_left ? 2.f * tx - right_x : right_x;
}

static void smooth_tag_step( smooth_tag_t& t, const bool company, const float now, const float dt, const slide_dir_t& dir = { }, const bool center = false )
{
	const float rate      = center ? k_smooth_center : k_smooth_position;
	float position_smooth = rate;
	if ( t.m_removing && company && !center ) {
		const float to_go          = ( t.m_target_x - t.m_x ) * dir.m_ux + ( t.m_target_y - t.m_y ) * dir.m_uy;
		const float total_distance = std::max( 1.f, std::fabs( to_go ) + 220.f );
		const float remaining      = std::clamp( to_go / total_distance, 0.f, 1.f );
		position_smooth *= 0.7f + 1.5f * remaining;
	}

	const float opacity_target = ( !t.m_removing && now < t.m_appear_until ) ? 0.f : t.m_target_opacity;
	const float fade           = center ? k_smooth_center : t.m_removing ? k_smooth_opacity_out : k_smooth_opacity_in;
	t.m_opacity                = rido_lerp( t.m_opacity, opacity_target, fade, dt );
	t.m_x                      = rido_lerp( t.m_x, t.m_target_x, dir.m_ux != 0.f ? position_smooth : rate, dt );
	t.m_y                      = rido_lerp( t.m_y, t.m_target_y, dir.m_uy != 0.f ? position_smooth : rate, dt );

	if ( std::fabs( t.m_target_x - t.m_x ) <= 0.75f )
		t.m_x = t.m_target_x;
	if ( std::fabs( t.m_target_y - t.m_y ) <= 0.75f )
		t.m_y = t.m_target_y;
	if ( std::fabs( t.m_target_opacity - t.m_opacity ) <= 0.015f )
		t.m_opacity = t.m_target_opacity;
}

static void keybinds_smooth( const std::vector< key_pending_t >& pending, ImFont* font, const float fs, const float dt, const float base, const bool horizontal,
                             const bool shadow_detect, const shadow_opts_t& shadow )
{
	constexpr float k_detect_smooth = 20.f, k_detect_hold = 0.25f;

	s_smooth_clock += dt;
	const float now = s_smooth_clock;
	const float W   = g_ctx.m_width;

	const auto find = [ & ]( const int id ) -> int {
		for ( std::size_t i = 0; i < s_smooth_tags.size( ); ++i )
			if ( s_smooth_tags[ i ].m_id == id )
				return static_cast< int >( i );
		return -1;
	};

	const auto live_count = [ & ]( ) {
		std::size_t count = 0;
		for ( const auto& t : s_smooth_tags )
			if ( !t.m_removing )
				++count;
		return count;
	};

	std::size_t final_active = live_count( );
	for ( const auto& p : pending ) {
		if ( !p.m_active )
			continue;

		const int i = find( p.m_id );
		if ( i < 0 || s_smooth_tags[ i ].m_removing )
			++final_active;
	}
	const float batch_spawn = smooth_spawn_x( final_active );

	const float drop = k_smooth_spawn_drop * ( g_ctx.m_height > 0.f ? g_ctx.m_height / 1080.f : 1.f );

	const int fallback = horizontal ? smooth_origin_right : smooth_origin_bottom;
	const bool center  = GET_VARIABLE( g_variables.m_key_indicators_smooth_origin, int ) == smooth_origin_center;

	const auto start_removing = [ & ]( smooth_tag_t& t ) {
		t.m_removing       = true;
		t.m_target_opacity = 0.f;
		if ( center )
			return;
		const slide_dir_t dir = key_slide_dir( fallback, t.m_angle );
		const float primary   = !dir.m_axis_y ? ( t.m_spawn_x != 0.f ? t.m_spawn_x : slide_spawn_x( dir, smooth_spawn_x( live_count( ) ), t.m_size.x ) )
		                                      : ( t.m_spawn_y != 0.f ? t.m_spawn_y : t.m_y + ( dir.m_side == smooth_origin_top ? -drop : drop ) );
		ImVec2 to             = slide_from( dir, t.m_target_x, t.m_target_y, primary );
		if ( key_drive_by( ) )
			to = drive_by_exit( to, t.m_target_x, t.m_target_y );
		t.m_target_x = to.x;
		t.m_target_y = to.y;
	};

	bool listed[ label_max ]{ };
	for ( const auto& p : pending ) {
		listed[ p.m_id ] = true;
		int i            = find( p.m_id );

		if ( p.m_active ) {
			if ( i < 0 ) {
				smooth_tag_t t{ };
				t.m_id                = p.m_id;
				t.m_opacity           = 0.f;
				t.m_target_opacity    = 1.f;
				t.m_appear_until      = now + k_smooth_appear_delay;
				t.m_detect_hold_until = p.m_success ? now + k_detect_hold : 0.f;
				t.m_target_detect     = p.m_success ? 1.f : 0.f;
				t.m_x = t.m_target_x = t.m_spawn_x = batch_spawn;
				t.m_fresh                          = true;
				t.m_angle                          = key_slide_roll( );
				s_smooth_tags.push_back( std::move( t ) );
				i = static_cast< int >( s_smooth_tags.size( ) ) - 1;
			} else {
				smooth_tag_t& t = s_smooth_tags[ i ];

				if ( t.m_removing ) {
					t.m_removing       = false;
					t.m_opacity        = 0.f;
					t.m_target_opacity = 1.f;
					t.m_appear_until   = now + k_smooth_appear_delay;
					t.m_spawn_x        = batch_spawn;
					t.m_x              = batch_spawn;
					t.m_fresh          = true;
					t.m_angle          = key_slide_roll( );
				}

				if ( p.m_success )
					t.m_detect_hold_until = now + k_detect_hold;
				t.m_target_detect = ( p.m_success || t.m_detect_hold_until > now ) ? 1.f : 0.f;
			}

			s_smooth_tags[ i ].m_text       = p.m_text;
			s_smooth_tags[ i ].m_has_detect = p.m_detect;
			s_smooth_tags[ i ].m_predicted  = p.m_predicted;
		} else if ( i >= 0 && !s_smooth_tags[ i ].m_removing )
			start_removing( s_smooth_tags[ i ] );
	}

	for ( auto& t : s_smooth_tags )
		if ( !listed[ t.m_id ] && !t.m_removing )
			start_removing( t );

	for ( auto& t : s_smooth_tags )
		t.m_size = font->CalcTextSizeA( fs, FLT_MAX, 0.f, t.m_text.c_str( ) );

	const float gap = static_cast< float >( GET_VARIABLE( g_variables.m_key_indicators_spacing, int ) );
	const float y0  = g_ctx.m_height - base;
	float spawn_y   = y0 + drop;
	float mid_y     = y0;
	if ( horizontal ) {
		const float spacing = fs * 0.2f + gap;
		float total         = -spacing;
		for ( const auto& t : s_smooth_tags )
			if ( !t.m_removing )
				total += t.m_size.x + spacing;

		float x = W * 0.5f - total * 0.5f;
		for ( auto& t : s_smooth_tags ) {
			if ( t.m_removing )
				continue;

			t.m_target_y = y0;
			t.m_target_x = x;
			x += t.m_size.x + spacing;
		}
	} else {
		float y = y0;
		for ( auto& t : s_smooth_tags ) {
			if ( t.m_removing )
				continue;

			t.m_target_x = ( W - t.m_size.x ) * 0.5f;
			t.m_target_y = y;
			y += t.m_size.y + gap;
		}
		spawn_y = y + drop;
		if ( y > y0 )
			mid_y = ( y0 + y - gap ) * 0.5f;
	}

	const auto middle = [ & ]( const smooth_tag_t& t ) { return ImVec2( ( W - t.m_size.x ) * 0.5f, horizontal ? y0 : mid_y - t.m_size.y * 0.5f ); };

	for ( auto& t : s_smooth_tags ) {
		if ( center && t.m_removing ) {
			const ImVec2 c = middle( t );
			t.m_target_x   = c.x;
			t.m_target_y   = c.y;
		}
		if ( !t.m_fresh )
			continue;
		t.m_fresh = false;
		if ( center ) {
			const ImVec2 c = middle( t );
			t.m_x          = c.x;
			t.m_y          = c.y;
			continue;
		}
		const slide_dir_t dir = key_slide_dir( fallback, t.m_angle );
		float primary         = 0.f;
		if ( !dir.m_axis_y )
			primary = t.m_spawn_x = slide_spawn_x( dir, t.m_spawn_x, t.m_size.x );
		else
			primary = t.m_spawn_y = dir.m_side == smooth_origin_top ? ( horizontal ? y0 - drop : y0 - gap - drop - t.m_size.y ) : spawn_y;
		const ImVec2 from = slide_from( dir, t.m_target_x, t.m_target_y, primary );
		t.m_x             = from.x;
		t.m_y             = from.y;
	}

	std::size_t visible = 0;
	for ( const auto& t : s_smooth_tags )
		if ( t.m_opacity > 0.01f || !t.m_removing )
			++visible;

	for ( auto it = s_smooth_tags.begin( ); it != s_smooth_tags.end( ); ) {
		smooth_tag_t& t = *it;

		smooth_tag_step( t, visible > 1, now, dt, key_exit_dir( fallback, t.m_angle ), center );

		t.m_detect = rido_lerp( t.m_detect, t.m_target_detect, k_detect_smooth, dt );

		if ( t.m_opacity > 0.01f ) {
			const indicator_colors_t colors = t.m_has_detect ? key_colors_at( t.m_detect, shadow_detect, shadow.m_color, t.m_predicted, shadow.m_outline_color )
			                                                 : key_colors_plain( shadow.m_color, shadow.m_outline_color );

			push_label( font, fs, ImVec2( std::round( t.m_x + 0.2f ), std::round( t.m_y ) ), t.m_text, colors.m_text.get_u32( t.m_opacity ),
			            colors.m_shadow.get_u32( t.m_opacity ), shadow, colors.m_outline.get_u32( t.m_opacity ) );
			if ( !t.m_removing )
				part_mark( t.m_id, t.m_x, t.m_y, t.m_size );
		}

		if ( t.m_removing && t.m_opacity < 0.02f )
			it = s_smooth_tags.erase( it );
		else
			++it;
	}
}

static unsigned long long s_mito_fire[ label_max ]{ };
static float s_mito_show[ label_max ]{ };
static float s_mito_hot[ label_max ]{ };
static float s_mito_slot[ label_max ]{ };

static void mito_reset_keybinds( )
{
	for ( int i = 0; i < label_max; ++i )
		s_mito_show[ i ] = s_mito_hot[ i ] = s_mito_slot[ i ] = 0.f;
}

static void keybinds_mitosis( const std::vector< key_pending_t >& pending, ImFont* font, const float fs, const float dt, const float base, const bool horizontal,
                              const bool shadow_detect, const shadow_opts_t& shadow, const bool squash )
{
	constexpr unsigned long long k_flash_ms = 180;
	constexpr float k_show_speed            = 4.f;
	constexpr float k_hot_speed             = 26.f;

	const unsigned long long now = GetTickCount64( );

	bool listed[ label_max ]{ };
	for ( const auto& p : pending )
		listed[ p.m_id ] = true;
	for ( int id = 0; id < label_max; ++id )
		if ( !listed[ id ] )
			s_mito_show[ id ] = s_mito_hot[ id ] = s_mito_slot[ id ] = 0.f;

	const auto frame = std::make_shared< mito_frame_t >( );
	mito_frame_t& f  = *frame;
	f.m_font         = font;
	f.m_fs           = fs;
	f.m_axis_x       = horizontal;
	f.m_blur         = shadow.m_blur;
	f.m_squash       = squash;
	f.m_off          = ImVec2( shadow.m_off_x, shadow.m_off_y );
	f.m_ring_px      = shadow.m_outline_px;

	int ent_id[ label_max ]{ };

	for ( const auto& p : pending ) {
		const int slot = p.m_id;

		if ( p.m_success )
			s_mito_fire[ slot ] = now;
		const bool flash = s_mito_fire[ slot ] != 0 && now - s_mito_fire[ slot ] < k_flash_ms;

		const float width   = font->CalcTextSizeA( fs, FLT_MAX, 0.f, p.m_text.c_str( ) ).x;
		s_mito_show[ slot ] = mig::FadeStep( s_mito_show[ slot ], p.m_active, dt, mig::SplitSpeed( k_show_speed, width, fs ) );
		s_mito_hot[ slot ]  = mig::Sat( s_mito_hot[ slot ] + dt * k_hot_speed * ( flash ? 1.f : -1.f ) );
		s_mito_slot[ slot ] = mig::Follow( s_mito_slot[ slot ], mig::EaseOut( s_mito_show[ slot ] ), dt, mig::kSlotRate );

		if ( s_mito_show[ slot ] <= 0.001f && s_mito_slot[ slot ] <= 0.002f ) {
			s_mito_slot[ slot ] = 0.f;
			continue;
		}

		const indicator_colors_t colors = p.m_detect ? key_colors_at( s_mito_hot[ slot ], shadow_detect, shadow.m_color, p.m_predicted, shadow.m_outline_color )
		                                             : key_colors_plain( shadow.m_color, shadow.m_outline_color );

		if ( f.m_n < label_max )
			ent_id[ f.m_n ] = slot;
		mito_add_ent( f, p.m_text.c_str( ), colors.m_text.get_u32( ), shadow.m_on ? colors.m_shadow.get_u32( ) : 0u, colors.m_text.base< e_color_type::color_type_r >( ),
		              colors.m_text.base< e_color_type::color_type_g >( ), colors.m_text.base< e_color_type::color_type_b >( ), s_mito_show[ slot ],
		              s_mito_slot[ slot ], nullptr, 0.f, shadow.m_outline ? colors.m_outline.get_u32( ) : 0u );
	}

	if ( f.m_n <= 0 )
		return;

	const float gap = static_cast< float >( GET_VARIABLE( g_variables.m_key_indicators_spacing, int ) );
	if ( horizontal )
		mito_layout_row( f, f.m_fs * 0.2f + gap, g_ctx.m_height - base );
	else {
		float y = std::floor( g_ctx.m_height - base );
		for ( int i = 0; i < f.m_n; ++i ) {
			mito_ent_t& e = f.m_ents[ i ];
			e.m_pos       = ImVec2( std::floor( ( g_ctx.m_width - e.m_size.x ) * 0.5f ), y );
			y += ( e.m_size.y + gap ) * e.m_anim;
		}
	}

	for ( int i = 0; i < f.m_n; ++i )
		part_mark( ent_id[ i ], f.m_ents[ i ].m_pos.x, f.m_ents[ i ].m_pos.y, f.m_ents[ i ].m_size );

	mitosis_queue( frame );
}

static void kamibebra_text( ImFont* font, const float fs, const float x, const float y, const std::string& text, const ImVec4& color )
{
	push_label( font, fs, ImVec2( std::round( x ), std::round( y ) ), text, ImGui::ColorConvertFloat4ToU32( color ), 0u, { false, 0.f } );
}

static void kamibebra_shadowed( ImFont* font, const float fs, const float s, const float x, const float y, const std::string& text, const ImVec4& color,
                                const shadow_opts_t& shadow, const float shadow_alpha )
{
	if ( !shadow.m_on ) {
		const float a = ( 200.f / 255.f ) * color.w;
		kamibebra_text( font, fs, x + std::round( s ), y + std::round( s ), text, ImVec4( 0.f, 0.f, 0.f, a ) );
		kamibebra_text( font, fs, x + std::round( 2.f * s ), y + std::round( 2.f * s ), text, ImVec4( 0.f, 0.f, 0.f, a * 0.25f ) );
	}
	push_label( font, fs, ImVec2( std::round( x ), std::round( y ) ), text, ImGui::ColorConvertFloat4ToU32( color ), shadow_u32( shadow.m_color, shadow_alpha ),
	            shadow );
}

struct kamibebra_tag_t {
	int m_id           = 0;
	std::string m_text = { };
	ImVec2 m_size      = { };
	float m_opacity = 0.f, m_target_opacity = 1.f;
	float m_x = 0.f, m_target_x = 0.f, m_spawn_x = 0.f;
	float m_y = 0.f, m_target_y = 0.f;
	bool m_removing = false, m_detect = false, m_predicted = false;
	float m_angle    = 0.f;
	float m_detect_t = 0.f, m_target_detect = 0.f;
	float m_appear_until = 0.f, m_detect_hold_until = 0.f;
};

static std::vector< kamibebra_tag_t > s_kamibebra_tags;
static float s_kamibebra_clock = 0.f;

static void keybinds_kamibebra( const std::vector< key_pending_t >& pending, ImFont* font, const float fs, const float scale, const float dt, const float base,
                                const bool horizontal, const shadow_opts_t& shadow, const bool shadow_detect )
{
	constexpr float k_opacity = 10.f, k_position = 9.5f, k_detect = 4.5f, k_detect_hold = 0.25f, k_detect_max = 0.75f, k_appear = 0.09f,
	                k_remove_opacity = 2.35f, k_spacing = 4.f;

	const float s = std::clamp( scale, k_indicator_scale_min, k_indicator_scale_max );

	s_kamibebra_clock += dt;
	const float now = s_kamibebra_clock;
	const float W   = g_ctx.m_width;
	const float gap = static_cast< float >( GET_VARIABLE( g_variables.m_key_indicators_spacing, int ) );
	const float y0  = g_ctx.m_height - base;

	const int side   = key_slide_dir( smooth_origin_right, 0.f ).m_side;
	const float drop = ( side == smooth_origin_top ? -k_smooth_spawn_drop : k_smooth_spawn_drop ) * ( g_ctx.m_height > 0.f ? g_ctx.m_height / 1080.f : 1.f );

	const auto find = [ & ]( const int id ) -> kamibebra_tag_t* {
		for ( auto& t : s_kamibebra_tags )
			if ( t.m_id == id )
				return &t;
		return nullptr;
	};

	const auto live_count = [ & ]( ) {
		std::size_t count = 0;
		for ( const auto& t : s_kamibebra_tags )
			if ( !t.m_removing )
				++count;
		return count;
	};

	float mid_y       = y0;
	const auto recalc = [ & ]( ) {
		if ( !horizontal ) {
			float y = y0;
			for ( auto& t : s_kamibebra_tags ) {
				if ( t.m_removing )
					continue;
				t.m_target_x = std::round( ( W - t.m_size.x ) * 0.5f );
				t.m_target_y = y;
				y += t.m_size.y + gap;
			}
			mid_y = y > y0 ? ( y0 + y - gap ) * 0.5f : y0;
			return;
		}

		const float spacing = std::round( k_spacing * s ) + gap;
		float total         = -spacing;
		for ( const auto& t : s_kamibebra_tags )
			if ( !t.m_removing )
				total += t.m_size.x + spacing;

		float x = W * 0.5f - total * 0.5f;
		for ( auto& t : s_kamibebra_tags ) {
			if ( t.m_removing )
				continue;
			t.m_target_x = x;
			t.m_target_y = y0;
			x += t.m_size.x + spacing;
		}
	};

	const bool center = GET_VARIABLE( g_variables.m_key_indicators_smooth_origin, int ) == smooth_origin_center;
	const auto middle = [ & ]( const kamibebra_tag_t& t ) {
		return ImVec2( std::round( ( W - t.m_size.x ) * 0.5f ), horizontal ? y0 : std::round( mid_y - t.m_size.y * 0.5f ) );
	};

	const auto start_removing = [ & ]( kamibebra_tag_t& t ) {
		t.m_removing       = true;
		t.m_target_opacity = 0.f;
		recalc( );
		if ( center ) {
			const ImVec2 c = middle( t );
			t.m_target_x   = c.x;
			t.m_target_y   = c.y;
			return;
		}
		const slide_dir_t dir = key_slide_dir( smooth_origin_right, t.m_angle );
		const float primary   = !dir.m_axis_y ? ( t.m_spawn_x != 0.f ? t.m_spawn_x : slide_spawn_x( dir, smooth_spawn_x( live_count( ) ), t.m_size.x ) )
		                                      : t.m_target_y + drop;
		ImVec2 to             = slide_from( dir, t.m_target_x, t.m_target_y, primary );
		if ( key_drive_by( ) )
			to = drive_by_exit( to, t.m_target_x, t.m_target_y );
		t.m_target_x = to.x;
		t.m_target_y = to.y;
	};

	std::size_t final_active = live_count( );
	for ( const auto& p : pending ) {
		if ( !p.m_active )
			continue;
		const kamibebra_tag_t* const t = find( p.m_id );
		if ( !t || t->m_removing )
			++final_active;
	}
	const float batch_spawn = smooth_spawn_x( final_active );

	const auto place_spawn = [ & ]( kamibebra_tag_t& t ) {
		t.m_angle = key_slide_roll( );
		if ( center ) {
			const ImVec2 c   = middle( t );
			t.m_x            = c.x;
			t.m_y            = c.y;
			t.m_appear_until = 0.f;
			return;
		}
		const slide_dir_t dir = key_slide_dir( smooth_origin_right, t.m_angle );
		const float primary   = !dir.m_axis_y ? ( t.m_spawn_x = slide_spawn_x( dir, batch_spawn, t.m_size.x ) ) : t.m_target_y + drop;
		const ImVec2 from     = slide_from( dir, t.m_target_x, t.m_target_y, primary );
		t.m_x                 = from.x;
		t.m_y                 = from.y;
	};

	bool listed[ label_max ]{ };
	for ( const auto& p : pending ) {
		listed[ p.m_id ]     = true;
		kamibebra_tag_t* tag = find( p.m_id );

		if ( p.m_active ) {
			if ( !tag ) {
				kamibebra_tag_t t{ };
				t.m_id                = p.m_id;
				t.m_text              = p.m_text;
				t.m_size              = font->CalcTextSizeA( fs, FLT_MAX, 0.f, t.m_text.c_str( ) );
				t.m_appear_until      = now + k_appear;
				t.m_detect_hold_until = p.m_success ? now + k_detect_hold : 0.f;
				t.m_target_detect     = p.m_success ? 1.f : 0.f;
				t.m_predicted         = p.m_predicted;
				t.m_x = t.m_target_x = t.m_spawn_x = batch_spawn;
				s_kamibebra_tags.push_back( std::move( t ) );
				recalc( );
				place_spawn( s_kamibebra_tags.back( ) );
			} else {
				if ( tag->m_removing ) {
					tag->m_removing       = false;
					tag->m_opacity        = 0.f;
					tag->m_target_opacity = 1.f;
					tag->m_appear_until   = now + k_appear;
					recalc( );
					place_spawn( *tag );
				}
				if ( p.m_success )
					tag->m_detect_hold_until = now + k_detect_hold;
				tag->m_detect = p.m_success || tag->m_detect_hold_until > now;
				if ( p.m_success )
					tag->m_predicted = p.m_predicted;
				tag->m_target_detect = tag->m_detect ? 1.f : 0.f;
				tag->m_text          = p.m_text;
			}
		} else if ( tag && !tag->m_removing )
			start_removing( *tag );
	}

	for ( auto& t : s_kamibebra_tags )
		if ( !listed[ t.m_id ] && !t.m_removing )
			start_removing( t );

	if ( !s_kamibebra_tags.empty( ) ) {
		for ( auto& t : s_kamibebra_tags )
			t.m_size = font->CalcTextSizeA( fs, FLT_MAX, 0.f, t.m_text.c_str( ) );
		recalc( );
	}

	std::size_t visible = 0;
	for ( const auto& t : s_kamibebra_tags )
		if ( t.m_opacity > 0.01f || !t.m_removing )
			++visible;

	const c_color accent = GET_VARIABLE( g_variables.m_indicator_kamibebra_accent, c_color );
	const ImVec4 acc( accent.base< e_color_type::color_type_r >( ), accent.base< e_color_type::color_type_g >( ), accent.base< e_color_type::color_type_b >( ), 1.f );

	for ( auto it = s_kamibebra_tags.begin( ); it != s_kamibebra_tags.end( ); ) {
		kamibebra_tag_t& t = *it;

		float position_smooth = center ? k_smooth_center : k_position;
		if ( t.m_removing && visible > 1 && !center ) {
			const slide_dir_t dir = key_exit_dir( smooth_origin_right, t.m_angle );
			const float to_go     = ( t.m_target_x - t.m_x ) * dir.m_ux + ( t.m_target_y - t.m_y ) * dir.m_uy;
			const float total     = std::max( std::round( s ), std::fabs( to_go ) + 220.f * s );
			const float remaining = std::clamp( to_go / total, 0.f, 1.f );
			position_smooth *= 0.7f + 1.5f * remaining;
		}

		const float opacity_target = ( !t.m_removing && now < t.m_appear_until ) ? 0.f : t.m_target_opacity;
		t.m_opacity = rido_lerp( t.m_opacity, opacity_target, center ? k_smooth_center : k_opacity * ( t.m_removing ? k_remove_opacity : 1.f ), dt );
		t.m_x       = rido_lerp( t.m_x, t.m_target_x, position_smooth, dt );
		t.m_y       = rido_lerp( t.m_y, t.m_target_y, position_smooth, dt );
		if ( std::fabs( t.m_target_x - t.m_x ) <= std::round( 0.75f * s ) )
			t.m_x = t.m_target_x;
		if ( std::fabs( t.m_target_y - t.m_y ) <= std::round( 0.75f * s ) )
			t.m_y = t.m_target_y;
		if ( std::fabs( t.m_target_opacity - t.m_opacity ) <= 0.015f )
			t.m_opacity = t.m_target_opacity;
		t.m_detect_t = rido_lerp( t.m_detect_t, t.m_target_detect, k_detect, dt );

		const float tx = std::round( t.m_x + 0.2f * s ), ty = std::round( t.m_y );
		if ( t.m_opacity > 0.01f ) {
			const float d = std::min( t.m_detect_t, k_detect_max );
			if ( !shadow.m_on ) {
				ImVec4 shade( acc.x * d, acc.y * d, acc.z * d, ( t.m_detect ? 0.85f : 200.f / 255.f ) * t.m_opacity );
				kamibebra_text( font, fs, tx + std::round( s ), ty + std::round( s ), t.m_text, shade );
				shade.w *= d > 0.01f ? 0.45f : 0.25f;
				kamibebra_text( font, fs, tx + std::round( 2.f * s ), ty + std::round( 2.f * s ), t.m_text, shade );
			}

			if ( d > 0.01f ) {
				const float a = d * t.m_opacity;
				const ImVec4 accent_glow( acc.x, acc.y, acc.z, a * 0.2f ), white_glow( 1.f, 1.f, 1.f, a * 0.3f );
				static constexpr float k_dirs[ 4 ][ 2 ] = { { -1.f, 0.f }, { 1.f, 0.f }, { 0.f, -1.f }, { 0.f, 1.f } };
				for ( const auto& dir : k_dirs ) {
					kamibebra_text( font, fs, tx + dir[ 0 ] * 0.5f * s, ty + dir[ 1 ] * 0.5f * s, t.m_text, accent_glow );
					kamibebra_text( font, fs, tx + dir[ 0 ] * 0.25f * s, ty + dir[ 1 ] * 0.25f * s, t.m_text, white_glow );
				}
			}
		}

		const indicator_colors_t colors = key_colors_at( std::min( t.m_detect_t, 1.f ), shadow_detect, shadow.m_color, t.m_predicted, shadow.m_outline_color );
		push_label( font, fs, ImVec2( tx, ty ), t.m_text, colors.m_text.get_u32( t.m_opacity ), colors.m_shadow.get_u32( t.m_opacity ), shadow,
		            colors.m_outline.get_u32( t.m_opacity ) );
		if ( !t.m_removing )
			part_mark( t.m_id, tx, ty, t.m_size );

		if ( t.m_removing && t.m_opacity < 0.02f )
			it = s_kamibebra_tags.erase( it );
		else
			++it;
	}
}

struct kami_ghost_t {
	std::string m_text;
	ImVec2 m_at;
	float m_born;
};

static std::vector< kami_ghost_t > s_kami_key_ghosts;
static bool s_kami_key_was[ label_max ]{ };
static ImVec2 s_kami_key_at[ label_max ]{ };

static float s_static_key_alpha[ label_max ]{ };

static void keybind_indicators( const snapshot_t& snap )
{
	s_glow_slot = s_q.size( );
	s_glow_font = nullptr;

	std::vector< key_pending_t > pending;

	const auto& key_indicators = GET_VARIABLE( g_variables.m_key_indicators, std::vector< bool > );
	const auto toggled         = [ & ]( const int toggle ) { return key_indicators.size( ) > static_cast< std::size_t >( toggle ) && key_indicators[ toggle ]; };

	const bool custom_labels = GET_VARIABLE( g_variables.m_key_indicators_custom_labels, bool );
	const auto& labels       = GET_VARIABLE( g_variables.m_key_indicators_labels, std::vector< std::string > );

	const shadow_opts_t shadow =
		shadow_opts_of( GET_VARIABLE( g_variables.m_key_indicators_shadow, bool ), GET_VARIABLE( g_variables.m_key_indicators_shadow_blur, float ),
	                    GET_VARIABLE( g_variables.m_key_indicators_shadow_color, c_color ), g_variables.m_key_indicators_outline,
	                    g_variables.m_key_indicators_outline_color, g_variables.m_key_indicators_outline_px, g_variables.m_key_indicators_shadow_x,
	                    g_variables.m_key_indicators_shadow_y );

	const bool shadow_detect = shadow.m_on && GET_VARIABLE( g_variables.m_key_indicators_shadow_detect, bool );

	const auto push = [ & ]( const e_keybind_labels id, const bool detect, const bool success, const bool active, const bool predicted ) {
		const char* name      = k_keybind_labels[ id ][ 1 ];
		const bool use_custom = custom_labels && static_cast< std::size_t >( id ) < labels.size( ) && !labels[ id ].empty( );
		pending.push_back( { id, use_custom ? labels[ id ] : std::string( name ), detect, success, active, predicted } );
	};

	static bool s_lit_predicted[ label_max ]{ };

	const auto key  = [ & ]( const std::uint32_t bind ) { return check_input( GET_VARIABLE( bind, key_bind_t ) ); };
	const auto lit  = [ & ]( const e_keybind_labels id ) { return snap.m_success[ id ]; };
	const auto add  = [ & ]( const e_keybind_labels id, const bool active ) { push( id, false, false, active, false ); };
	const auto add_hit = [ & ]( const e_keybind_labels id, const bool success, const bool active, const bool predicted = false ) {
		if ( success )
			s_lit_predicted[ id ] = predicted;
		push( id, true, success, active, s_lit_predicted[ id ] );
	};

	if ( GET_VARIABLE( g_variables.m_mv_edge_bug, bool ) && toggled( key_eb ) )
		add_hit( label_eb, lit( label_eb ), key( g_variables.m_mv_edge_bug_key ), snap.m_predicted[ label_eb ] );
	if ( GET_VARIABLE( g_variables.m_mv_edge_skip, bool ) && toggled( key_es ) )
		add_hit( label_es, lit( label_es ), key( g_variables.m_mv_edge_skip_key ), true );
	if ( GET_VARIABLE( g_variables.m_mv_pixel_surf, bool ) && toggled( key_ps ) )
		add_hit( label_ps, lit( label_ps ), key( g_variables.m_mv_pixel_surf_key ), snap.m_predicted[ label_ps ] );
	if ( GET_VARIABLE( g_variables.m_mv_edge_jump, bool ) && toggled( key_ej ) )
		add( label_ej, key( g_variables.m_mv_edge_jump_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_long_jump, bool ) && toggled( key_lj ) )
		add( label_lj, key( g_variables.m_mv_long_jump_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_delay_hop, bool ) && toggled( key_dh ) )
		add( label_dh, key( g_variables.m_mv_delay_hop_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_mini_jump, bool ) && toggled( key_mj ) )
		add( label_mj, key( g_variables.m_mv_mini_jump_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_jump_bug, bool ) && toggled( key_jb ) )
		add_hit( label_jb, lit( label_jb ), key( g_variables.m_mv_jump_bug_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_texture_bug, bool ) && toggled( key_tb ) )
		add_hit( label_tb, lit( label_tb ), key( g_variables.m_mv_texture_bug_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_head_surf, bool ) && toggled( key_hs ) )
		add_hit( label_hs, lit( label_hs ), key( g_variables.m_mv_head_surf_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_rise_bug, bool ) && toggled( key_rb ) )
		add_hit( label_rb, lit( label_rb ), key( g_variables.m_mv_rise_bug_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_bounce, bool ) && toggled( key_bounce ) )
		add_hit( label_bounce, lit( label_bounce ), key( g_variables.m_mv_bounce_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_auto_bounce, bool ) && toggled( key_ab ) )
		add( label_ab, key( g_variables.m_mv_auto_bounce_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_surf_glue, bool ) && toggled( key_sg ) )
		add_hit( label_sg, lit( label_sg ), key( g_variables.m_mv_surf_glue_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_corner_stuck, bool ) && toggled( key_cs ) )
		add_hit( label_cs, lit( label_cs ), key( g_variables.m_mv_corner_stuck_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_air_strafe, bool ) && toggled( key_st ) )
		add( label_as, key( g_variables.m_mv_air_strafe_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_fast_ladder, bool ) && toggled( key_fl ) )
		add( label_fl, key( g_variables.m_mv_fast_ladder_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_fireman, bool ) && toggled( key_fr ) )
		add_hit( label_fr, lit( label_fr ), key( g_variables.m_mv_fireman_key ) );
	if ( GET_VARIABLE( g_variables.m_mv_ladder_glide, bool ) && toggled( key_lg ) )
		add( label_lg, key( g_variables.m_mv_ladder_glide_key ) );

	float fs              = 0.f;
	ImFont* const font    = indicator_font( GET_VARIABLE( g_variables.m_key_indicators_scale, float ), fs );
	const float dt        = ImGui::GetIO( ).DeltaTime;
	const float base      = static_cast< float >( GET_VARIABLE( g_variables.m_key_indicators_position, int ) );
	const bool horizontal = GET_VARIABLE( g_variables.m_key_indicators_horizontal, bool );
	const int style       = GET_VARIABLE( g_variables.m_key_indicators_style, int );

	if ( !font )
		return;

	{
		static const void *s_font = nullptr, *s_atlas = nullptr;
		static float s_fs = 0.f;
		if ( font != s_font || font->ContainerAtlas != s_atlas || fs != s_fs ) {
			s_font  = font;
			s_atlas = font->ContainerAtlas;
			s_fs    = fs;
			n_indicators::dbg( "FONT: keys font=%p atlas=%p main=%d base=%.1f fs=%.1f style=%d", s_font, s_atlas, font->ContainerAtlas == ImGui::GetIO( ).Fonts,
			                   font->FontSize, fs, style );
		}
	}

	s_glow_font = font;
	s_glow_fs   = fs;
	if ( GET_VARIABLE( g_variables.m_key_indicators_particles, bool ) || GET_VARIABLE( g_variables.m_key_indicators_glow, bool ) )
		part_track( pending, real_time( ) );

	if ( style != indicator_style_smooth )
		s_smooth_tags.clear( );
	const bool mito = style == indicator_style_mitosis || style == indicator_style_squash;
	if ( !mito )
		mito_reset_keybinds( );
	const bool kami = style == indicator_style_kamidere;
	if ( !kami ) {
		s_kami_key_ghosts.clear( );
		std::fill( std::begin( s_kami_key_was ), std::end( s_kami_key_was ), false );
	}

	if ( style != indicator_style_kamibebra )
		s_kamibebra_tags.clear( );

	if ( style == indicator_style_smooth ) {
		keybinds_smooth( pending, font, fs, dt, base, horizontal, shadow_detect, shadow );
		return;
	}

	if ( style == indicator_style_kamibebra ) {
		keybinds_kamibebra( pending, font, fs, GET_VARIABLE( g_variables.m_key_indicators_scale, float ), dt, base, horizontal, shadow, shadow_detect );
		return;
	}

	if ( mito ) {
		keybinds_mitosis( pending, font, fs, dt, base, horizontal, shadow_detect, shadow, style == indicator_style_squash );
		return;
	}

	const c_color shadow_tint = kami ? GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color ) : shadow.m_color;
	const float real          = real_time( );

	if ( kami ) {
		bool listed[ label_max ]{ };
		for ( const auto& p : pending ) {
			listed[ p.m_id ] = true;
			if ( s_kami_key_was[ p.m_id ] && !p.m_active )
				s_kami_key_ghosts.push_back( { p.m_text, s_kami_key_at[ p.m_id ], real } );
			s_kami_key_was[ p.m_id ] = p.m_active;
		}
		for ( int id = 0; id < label_max; ++id )
			if ( !listed[ id ] )
				s_kami_key_was[ id ] = false;
	}

	std::erase_if( s_kami_key_ghosts, [ & ]( const kami_ghost_t& g ) {
		const float age = real - g.m_born;
		if ( age < 0.f || age >= k_kami_ghost_life )
			return true;
		kami_ghost_draw( font, fs, g.m_text, g.m_at, age, 25.f * GET_VARIABLE( g_variables.m_key_indicators_scale, float ) );
		return false;
	} );

	const auto kami_track = [ & ]( const key_pending_t& p, const ImVec2& pos ) {
		if ( kami )
			s_kami_key_at[ p.m_id ] = ImVec2( pos.x + 1.f, pos.y + 1.f );
	};

	const bool animate = style != indicator_style_static && !kami;

	const float static_fade = style == indicator_style_static ? GET_VARIABLE( g_variables.m_key_indicators_static_fade, float ) : 0.f;
	if ( static_fade > 0.f ) {
		bool listed[ label_max ]{ };
		for ( const auto& p : pending )
			listed[ p.m_id ] = true;
		for ( int id = 0; id < label_max; ++id )
			if ( !listed[ id ] )
				s_static_key_alpha[ id ] = 0.f;
	} else
		std::fill( std::begin( s_static_key_alpha ), std::end( s_static_key_alpha ), 0.f );

	const auto slot_of = [ & ]( const float v ) { return static_fade > 0.f ? 1.f : v; };

	const auto show_of = [ & ]( const key_pending_t& p ) -> float {
		if ( !animate ) {
			if ( static_fade <= 0.f )
				return p.m_active ? 1.f : 0.f;

			float& a         = s_static_key_alpha[ p.m_id ];
			const float step = dt / static_fade;
			a                = p.m_active ? std::min( a + step, 1.f ) : std::max( a - step, 0.f );
			return a;
		}

		ImAnimationHelper anim = ImAnimationHelper( HASH_RT( k_keybind_labels[ p.m_id ][ 1 ] ), dt );
		anim.Update( 3.f, p.m_active ? 3.f : -3.f );
		return anim.AnimationData->second;
	};

	const auto colors_of = [ & ]( const key_pending_t& p ) -> indicator_colors_t {
		if ( !p.m_detect )
			return key_colors_plain( shadow_tint, shadow.m_outline_color );

		if ( !animate )
			return key_colors_at( p.m_success ? 1.f : 0.f, shadow_detect, shadow_tint, p.m_predicted, shadow.m_outline_color );

		constexpr float fade_speed = 10.f;

		ImAnimationHelper fade = ImAnimationHelper( HASH_RT( k_keybind_labels[ p.m_id ][ 1 ] ) + 0x9E3779B9u, dt );
		return key_colors_at( fade.Update( fade_speed, p.m_success ? 1.f : -1.f ), shadow_detect, shadow_tint, p.m_predicted, shadow.m_outline_color );
	};

	if ( horizontal ) {
		struct render_entry_t {
			const key_pending_t* m_p;
			c_color m_color;
			c_color m_shadow;
			c_color m_outline;
			float m_anim;
			float m_slot;
			ImVec2 m_size;
		};

		std::vector< render_entry_t > entries;

		for ( const auto& p : pending ) {
			const indicator_colors_t colors = colors_of( p );

			const float v = show_of( p );
			if ( v <= 0.f )
				continue;

			entries.push_back( { &p, colors.m_text, colors.m_shadow, colors.m_outline, v, slot_of( v ), font->CalcTextSizeA( fs, FLT_MAX, 0.f, p.m_text.c_str( ) ) } );
		}

		const float spacing = fs * 0.2f + static_cast< float >( GET_VARIABLE( g_variables.m_key_indicators_spacing, int ) );

		float total     = 0.f;
		bool first_pass = true;
		for ( const auto& e : entries ) {
			if ( !first_pass )
				total += spacing * e.m_slot;
			total += e.m_size.x * e.m_slot;
			first_pass = false;
		}

		const float y = g_ctx.m_height - base;
		float x       = ( g_ctx.m_width - total ) / 2.f;

		bool first_draw = true;
		for ( const auto& e : entries ) {
			if ( !first_draw )
				x += spacing * e.m_slot;

			const float slot_width  = e.m_size.x * e.m_slot;
			const float slot_center = x + slot_width / 2.f;

			const ImVec2 pos( slot_center - e.m_size.x / 2.f, y );
			push_label( font, fs, pos, e.m_p->m_text, e.m_color.get_u32( e.m_anim ), e.m_shadow.get_u32( e.m_anim ), shadow, e.m_outline.get_u32( e.m_anim ) );
			kami_track( *e.m_p, pos );
			part_mark( e.m_p->m_id, pos.x, pos.y, e.m_size );

			x += slot_width;
			first_draw = false;
		}

		return;
	}

	const float gap = static_cast< float >( GET_VARIABLE( g_variables.m_key_indicators_spacing, int ) );
	float offset    = 0.f;
	for ( const auto& p : pending ) {
		const indicator_colors_t colors = colors_of( p );

		const float v = show_of( p );
		if ( v <= 0.f )
			continue;

		const auto text_size = font->CalcTextSizeA( fs, FLT_MAX, 0.f, p.m_text.c_str( ) );

		const ImVec2 pos( ( g_ctx.m_width - text_size.x ) / 2.f, g_ctx.m_height - offset - base );
		push_label( font, fs, pos, p.m_text, colors.m_text.get_u32( v ), colors.m_shadow.get_u32( v ), shadow, colors.m_outline.get_u32( v ) );
		kami_track( p, pos );
		part_mark( p.m_id, pos.x, pos.y, text_size );

		offset -= ( text_size.y + gap ) * slot_of( v );
	}
}

struct key_press_cell_t {
	const char* m_text;
	std::uint64_t m_button;
};

static constexpr key_press_cell_t k_key_press_grid[ 2 ][ 2 ][ 3 ] = {
	{ { { "A", IN_MOVELEFT }, { "W", IN_FORWARD }, { "D", IN_MOVERIGHT } }, { { "C", IN_DUCK }, { "S", IN_BACK }, { "J", IN_JUMP } } },
	{ { { "C", IN_DUCK }, { "W", IN_FORWARD }, { "J", IN_JUMP } }, { { "A", IN_MOVELEFT }, { "S", IN_BACK }, { "D", IN_MOVERIGHT } } },
};

static float s_key_press_anim[ 3 ][ 3 ]{ };

static void key_press( const snapshot_t& snap )
{
	float fs           = 0.f;
	ImFont* const font = indicator_font( GET_VARIABLE( g_variables.m_key_press_scale, float ), fs );
	if ( !font || !snap.m_has_cmd || !snap.m_alive )
		return;

	const std::uint64_t buttons = snap.m_buttons;
	const int mouse_dx          = snap.m_mouse_dx;

	const auto& grid       = k_key_press_grid[ std::clamp( GET_VARIABLE( g_variables.m_key_press_layout, int ), 0, 1 ) ];
	const int released     = GET_VARIABLE( g_variables.m_key_press_released, int );
	const bool duck_jump   = GET_VARIABLE( g_variables.m_key_press_duck_jump, bool );
	const ImVec4 on_color  = GET_VARIABLE( g_variables.m_key_press_color, c_color ).get_vec4( );
	const ImVec4 off_color = GET_VARIABLE( g_variables.m_key_press_color_released, c_color ).get_vec4( );
	const shadow_opts_t shadow =
		shadow_opts_of( GET_VARIABLE( g_variables.m_key_press_shadow, bool ), GET_VARIABLE( g_variables.m_key_press_shadow_blur, float ), c_color( 0.f, 0.f, 0.f, 1.f ),
	                    g_variables.m_key_press_outline, g_variables.m_key_press_outline_color, g_variables.m_key_press_outline_px,
	                    g_variables.m_key_press_shadow_x, g_variables.m_key_press_shadow_y );

	const float fade = GET_VARIABLE( g_variables.m_key_press_fade, float );
	const float step = fade > 0.f ? ImGui::GetIO( ).DeltaTime / fade : 1.f;

	const auto width_of = [ & ]( const char* text ) { return font->CalcTextSizeA( fs, FLT_MAX, 0.f, text ).x; };

	float cell_w = std::max( { width_of( "_" ), width_of( "<" ), width_of( ">" ) } );
	for ( const auto& row : grid )
		for ( const auto& cell : row )
			cell_w = std::max( cell_w, width_of( cell.m_text ) );

	const float pitch_x = cell_w + static_cast< float >( GET_VARIABLE( g_variables.m_key_press_gap_x, int ) );
	const float pitch_y = fs + static_cast< float >( GET_VARIABLE( g_variables.m_key_press_gap_y, int ) );
	const float cx      = g_ctx.m_width / 2.f + static_cast< float >( GET_VARIABLE( g_variables.m_key_press_offset_x, int ) );
	const float top     = g_ctx.m_height - static_cast< float >( GET_VARIABLE( g_variables.m_key_press_position, int ) );

	const auto draw_cell = [ & ]( const int row, const int col, const char* text, const bool down ) {
		float& a = s_key_press_anim[ row ][ col ];
		a        = std::clamp( a + ( down ? step : -step ), 0.f, 1.f );

		const float x = cx + static_cast< float >( col - 1 ) * pitch_x;
		const float y = std::round( top + static_cast< float >( row ) * pitch_y );

		const auto put = [ & ]( const char* t, const ImVec4& c ) {
			if ( c.w <= 0.f )
				return;
			push_label( font, fs, ImVec2( std::round( x - width_of( t ) * 0.5f ), y ), t, ImGui::ColorConvertFloat4ToU32( c ),
			            ImGui::ColorConvertFloat4ToU32( ImVec4( 0.f, 0.f, 0.f, c.w ) ), shadow );
		};
		const auto faded = []( ImVec4 c, const float k ) {
			c.w *= k;
			return c;
		};

		if ( released == 0 ) {
			put( "_", faded( off_color, 1.f - a ) );
			put( text, faded( on_color, a ) );
		} else if ( released == 1 )
			put( text, ImVec4( std::lerp( off_color.x, on_color.x, a ), std::lerp( off_color.y, on_color.y, a ), std::lerp( off_color.z, on_color.z, a ),
			                   std::lerp( off_color.w, on_color.w, a ) ) );
		else
			put( text, faded( on_color, a ) );
	};

	for ( int row = 0; row < 2; row++ )
		for ( int col = 0; col < 3; col++ ) {
			const key_press_cell_t& cell = grid[ row ][ col ];
			if ( !duck_jump && ( cell.m_button & ( IN_DUCK | IN_JUMP ) ) ) {
				s_key_press_anim[ row ][ col ] = 0.f;
				continue;
			}
			draw_cell( row, col, cell.m_text, ( buttons & cell.m_button ) != 0 );
		}

	if ( GET_VARIABLE( g_variables.m_key_press_mouse, bool ) ) {
		draw_cell( 2, 0, "<", mouse_dx < 0 );
		draw_cell( 2, 2, ">", mouse_dx > 0 );
	}
}

struct speed_smooth_t {
	smooth_tag_t m_main, m_pre;
	bool m_has_main = false, m_has_pre = false;
	float m_clock = 0.f, m_last_time = 0.f;
	float m_pre_across = 0.f;
};

struct speed_ghost_t {
	std::string m_main, m_pre;
	float m_born;
	float m_x, m_pre_x;
};

struct speed_kami_t {
	bool m_init       = false;
	float m_last_time = 0.f;
	float m_x = 0.f, m_pre_x = 0.f;
	float m_main_w = 0.f, m_pre_w = 0.f, m_pre_a = 0.f;
	std::vector< speed_ghost_t > m_ghosts;
};

struct speed_kamibebra_t {
	bool m_init       = false;
	float m_last_time = 0.f;
	float m_x         = 0.f;
	bool m_has_pre = false, m_pre_removing = false;
	std::string m_pre = { };
	float m_pre_opacity = 0.f, m_pre_x = 0.f, m_pre_target_x = 0.f;
	ImVec4 m_pre_color = ImVec4( 1.f, 1.f, 1.f, 0.f );
	bool m_pre_fresh   = false;
	ImVec2 m_pre_off = { }, m_pre_slide = { };
};

struct speed_pair_state_t {
	speed_smooth_t m_smooth;

	float m_show = 0.f;
	float m_slot = 0.f;

	speed_kami_t m_kami;
	speed_kamibebra_t m_kamibebra;
};

static speed_pair_state_t s_velocity_pair, s_stamina_pair, s_units_pair;

static void kami_touch( speed_kami_t& k )
{
	const float real = real_time( );
	if ( real - k.m_last_time > 0.25f || real < k.m_last_time )
		k = { };
	k.m_last_time = real;
}

struct speed_pair_opts_t {
	int m_pre_layout     = pre_layout_right;
	float m_pre_scale    = 1.f;
	int m_pre_align      = pre_align_bottom;
	bool m_took_off      = false;
	bool m_kami_glide    = false;
	int m_smooth_origin  = smooth_origin_auto;
	float m_smooth_angle = 0.f;
	bool m_smooth_random = false;
	bool m_drive_by      = false;
};

static void speed_pair( speed_pair_state_t& st, const int style, const char* anim_key, const std::string& main_text, const std::string& pre_value,
                        const ImColor& color, const float shadow_alpha, const float y, const bool show_pre, const shadow_opts_t& shadow, const float scale,
                        const speed_pair_opts_t& opts = { } )
{
	float fs           = 0.f;
	ImFont* const font = indicator_font( scale, fs );
	if ( !font )
		return;

	float pfs        = fs;
	ImFont* pfont    = font;
	const float pscl = std::clamp( scale * opts.m_pre_scale, k_indicator_scale_min, k_indicator_scale_max );
	if ( opts.m_pre_scale != 1.f ) {
		float f = 0.f;
		if ( ImFont* const pf = indicator_font( pscl, f ) ) {
			pfont = pf;
			pfs   = f;
		}
	}

	const float dt = ImGui::GetIO( ).DeltaTime;
	const float W  = g_ctx.m_width;

	const bool solo = main_text.empty( );

	if ( style != indicator_style_smooth )
		st.m_smooth = { };
	const bool mito = style == indicator_style_mitosis || style == indicator_style_squash;
	if ( !mito )
		st.m_show = st.m_slot = 0.f;
	if ( style != indicator_style_kamidere )
		st.m_kami = { };
	if ( style != indicator_style_kamibebra )
		st.m_kamibebra = { };

	const auto ink = []( const ImFont* f, const float size ) {
		const ImFontGlyph* const g = f->FindGlyph( '0' );
		const float s              = size / f->FontSize;
		return g ? ImVec2( g->Y0 * s, g->Y1 * s ) : ImVec2( 0.f, size );
	};

	if ( style == indicator_style_kamibebra ) {
		const float s = std::clamp( scale, k_indicator_scale_min, k_indicator_scale_max );

		speed_kamibebra_t& k = st.m_kamibebra;
		const float real     = real_time( );
		if ( real - k.m_last_time > 0.25f || real < k.m_last_time )
			k = { };
		k.m_last_time = real;

		if ( opts.m_took_off && show_pre ) {
			if ( !k.m_has_pre ) {
				k.m_pre_opacity = 0.f;
				k.m_pre_color   = ImVec4( 1.f, 1.f, 1.f, 0.f );
				k.m_pre_fresh   = true;
			} else
				k.m_pre_opacity = 1.f;
			k.m_has_pre      = true;
			k.m_pre_removing = false;
			k.m_pre          = pre_value;
		}
		if ( !show_pre && k.m_has_pre )
			k.m_pre_removing = true;

		const bool stacked     = opts.m_pre_layout == pre_layout_above || opts.m_pre_layout == pre_layout_below;
		const float spacing    = 5.f * s;
		const ImVec2 main_size = solo ? ImVec2( 0.f, 0.f ) : font->CalcTextSizeA( fs, FLT_MAX, 0.f, main_text.c_str( ) );
		const ImVec2 pre_size  = k.m_has_pre ? pfont->CalcTextSizeA( pfs, FLT_MAX, 0.f, k.m_pre.c_str( ) ) : ImVec2( 0.f, 0.f );

		const float target_x = k.m_has_pre && !k.m_pre_removing && !stacked ? ( W - ( main_size.x + std::round( spacing ) + pre_size.x ) ) * 0.5f
		                                                                    : ( W - main_size.x ) * 0.5f;
		if ( !k.m_init ) {
			k.m_x    = target_x;
			k.m_init = true;
		}
		const bool center = opts.m_smooth_origin == smooth_origin_center;
		k.m_x             = rido_lerp( k.m_x, target_x, center ? k_smooth_center : 8.5f, dt );

		const ImVec4 main_color = color.Value;
		if ( !solo )
			kamibebra_shadowed( font, fs, s, k.m_x + 0.2f * s, y, main_text, main_color, shadow, shadow_alpha );

		if ( k.m_has_pre ) {
			k.m_pre_opacity = rido_lerp( k.m_pre_opacity, k.m_pre_removing ? 0.f : 1.f, center ? k_smooth_center : 16.f * ( k.m_pre_removing ? 1.6f : 1.f ), dt );
			if ( stacked )
				k.m_pre_x = k.m_pre_target_x = std::round( ( W - pre_size.x ) * 0.5f );
			else if ( !k.m_pre_removing )
				k.m_pre_x = k.m_pre_target_x = k.m_x + main_size.x + spacing;
			else
				k.m_pre_x = rido_lerp( k.m_pre_x, k.m_pre_target_x, 12.f, dt );

			const ImVec4 target( main_color.x, main_color.y, main_color.z, k.m_pre_opacity * main_color.w );
			k.m_pre_color.x = rido_lerp( k.m_pre_color.x, target.x, 14.f * 0.96f, dt );
			k.m_pre_color.y = rido_lerp( k.m_pre_color.y, target.y, 14.f * 0.96f, dt );
			k.m_pre_color.z = rido_lerp( k.m_pre_color.z, target.z, 14.f * 0.96f, dt );
			k.m_pre_color.w = target.w;

			float pre_y = opts.m_pre_layout == pre_layout_above ? y - pre_size.y : y + main_size.y;
			if ( !stacked ) {
				const ImVec2 mi = ink( font, fs ), pi = ink( pfont, pfs );
				pre_y           = std::round( opts.m_pre_align == pre_align_top ? y + mi.x - pi.x : y + mi.y - pi.y );
			}

			const ImVec2 mid_off( std::round( ( W - pre_size.x ) * 0.5f ) - k.m_pre_x,
			                      stacked && !solo ? std::round( y + ( main_size.y - pre_size.y ) * 0.5f ) - pre_y : 0.f );
			if ( k.m_pre_fresh ) {
				k.m_pre_fresh = false;
				k.m_pre_slide = center ? mid_off : ImVec2( 0.f, 0.f );
				if ( opts.m_smooth_origin >= smooth_origin_right && opts.m_smooth_origin <= smooth_origin_top ) {
					const slide_dir_t dir =
						slide_dir( opts.m_smooth_origin, smooth_origin_right, opts.m_smooth_random ? slide_roll( opts.m_smooth_angle ) : opts.m_smooth_angle );
					const float drop =
						( dir.m_side == smooth_origin_top ? -k_smooth_spawn_drop : k_smooth_spawn_drop ) * ( g_ctx.m_height > 0.f ? g_ctx.m_height / 1080.f : 1.f );
					const float primary = !dir.m_axis_y ? slide_run_x( dir, smooth_spawn_x( 2 ), k.m_pre_x ) : pre_y + drop;
					const ImVec2 from   = slide_from( dir, k.m_pre_x, pre_y, primary );
					k.m_pre_slide       = ImVec2( from.x - k.m_pre_x, from.y - pre_y );
				}
				k.m_pre_off = k.m_pre_slide;
			}
			const ImVec2 back    = opts.m_drive_by ? ImVec2( -k.m_pre_slide.x, -k.m_pre_slide.y ) : k.m_pre_slide;
			const ImVec2 off_to  = k.m_pre_removing ? ( center ? mid_off : back ) : ImVec2( 0.f, 0.f );
			const float off_rate = center ? k_smooth_center : 9.5f;
			k.m_pre_off.x        = rido_lerp( k.m_pre_off.x, off_to.x, off_rate, dt );
			k.m_pre_off.y        = rido_lerp( k.m_pre_off.y, off_to.y, off_rate, dt );

			if ( k.m_pre_opacity > 0.01f )
				kamibebra_shadowed( pfont, pfs, pscl, k.m_pre_x + k.m_pre_off.x + 0.2f * s, pre_y + k.m_pre_off.y, k.m_pre, k.m_pre_color, shadow,
				                    shadow_alpha * k.m_pre_opacity );

			if ( k.m_pre_removing && k.m_pre_opacity < 0.01f )
				k.m_has_pre = k.m_pre_removing = false;
		}
		return;
	}

	const bool stacked         = opts.m_pre_layout == pre_layout_above || opts.m_pre_layout == pre_layout_below;
	const std::string pre_text = stacked ? pre_value : " " + pre_value;
	const ImVec2 main_size     = solo ? ImVec2( 0.f, 0.f ) : font->CalcTextSizeA( fs, FLT_MAX, 0.f, main_text.c_str( ) );
	const ImVec2 pre_size      = pfont->CalcTextSizeA( pfs, FLT_MAX, 0.f, pre_text.c_str( ) );

	float pre_y = opts.m_pre_layout == pre_layout_above ? y - pre_size.y : y + main_size.y;
	if ( !stacked ) {
		const ImVec2 mi = ink( font, fs ), pi = ink( pfont, pfs );
		pre_y           = std::round( opts.m_pre_align == pre_align_top ? y + mi.x - pi.x : y + mi.y - pi.y );
	}
	const float pre_centre_x = std::round( ( W - pre_size.x ) * 0.5f );

	const auto push = [ & ]( const bool pre, const ImVec2& position, const std::string& text, const ImColor& text_color, const float text_shadow_alpha ) {
		if ( text.empty( ) )
			return;
		push_label( pre ? pfont : font, pre ? pfs : fs, position, text, text_color, shadow_u32( shadow.m_color, text_shadow_alpha ), shadow );
	};

	if ( style == indicator_style_smooth ) {
		speed_smooth_t& s = st.m_smooth;
		smooth_tag_t& m   = s.m_main;
		smooth_tag_t& p   = s.m_pre;

		const float real = real_time( );
		if ( real - s.m_last_time > 0.25f || real < s.m_last_time )
			s = { };
		s.m_last_time = real;

		s.m_clock += dt;
		const float now = s.m_clock;

		const float x0 = ( W - main_size.x - ( show_pre && !stacked ? pre_size.x : 0.f ) ) * 0.5f;
		m.m_target_x   = x0;
		m.m_target_y   = y;

		if ( !s.m_has_main ) {
			m.m_x       = x0;
			m.m_y       = y;
			m.m_opacity = m.m_target_opacity = 1.f;
			s.m_has_main                     = true;
		}

		const bool center = opts.m_smooth_origin == smooth_origin_center;
		const ImVec2 mid( pre_centre_x, stacked && !solo ? std::round( y + ( main_size.y - pre_size.y ) * 0.5f ) : pre_y );
		const auto pre_dir = [ & ]( ) { return slide_dir( opts.m_smooth_origin, smooth_origin_right, opts.m_smooth_random ? p.m_angle : opts.m_smooth_angle ); };
		slide_dir_t dir    = pre_dir( );
		const float drop   = ( dir.m_side == smooth_origin_top ? -k_smooth_spawn_drop : k_smooth_spawn_drop ) * ( g_ctx.m_height > 0.f ? g_ctx.m_height / 1080.f : 1.f );

		if ( show_pre && ( !s.m_has_pre || p.m_removing ) ) {
			p                  = { };
			p.m_target_opacity = 1.f;
			p.m_appear_until   = now + k_smooth_appear_delay;
			p.m_angle          = opts.m_smooth_random ? slide_roll( opts.m_smooth_angle ) : 0.f;
			dir                = pre_dir( );
			const float anchor = stacked ? 0.f : m.m_x + main_size.x;
			const float tx     = stacked ? pre_centre_x : anchor;
			ImVec2 from        = mid;
			if ( !center ) {
				const float primary = !dir.m_axis_y ? ( p.m_spawn_x = slide_run_x( dir, smooth_spawn_x( 2 ), tx ) ) : ( p.m_spawn_y = pre_y + drop );
				from                = slide_from( dir, tx, pre_y, primary );
			}
			p.m_x       = from.x - anchor;
			p.m_y       = from.y;
			s.m_has_pre = true;
			n_indicators::dbg( "[spd] %s in spawn=%.0f,%.0f", anim_key, p.m_spawn_x, p.m_spawn_y );
		}

		if ( !show_pre && s.m_has_pre && !p.m_removing ) {
			p.m_removing       = true;
			p.m_target_opacity = 0.f;
			if ( !stacked )
				p.m_x = std::round( m.m_x + 0.2f ) + std::round( main_size.x + p.m_x ) - 0.2f;
			ImVec2 to = mid;
			if ( !center ) {
				const float primary = !dir.m_axis_y ? ( p.m_spawn_x != 0.f ? p.m_spawn_x : slide_run_x( dir, smooth_spawn_x( 2 ), p.m_x ) )
				                                    : ( p.m_spawn_y != 0.f ? p.m_spawn_y : p.m_y + drop );
				to                  = slide_from( dir, p.m_x, pre_y, primary );
				if ( opts.m_drive_by )
					to = drive_by_exit( to, p.m_x, pre_y );
			}
			p.m_target_x   = to.x;
			p.m_target_y   = to.y;
			s.m_pre_across = to.y - pre_y;
			n_indicators::dbg( "[spd] %s out a=%.2f x=%.0f text_a=%.2f shadow_a=%.2f", anim_key, p.m_opacity, p.m_x + 0.2f, color.Value.w, shadow_alpha );
		}

		if ( s.m_has_pre && !p.m_removing ) {
			p.m_target_x = stacked ? pre_centre_x : 0.f;
			p.m_target_y = pre_y;
			p.m_text     = pre_text;
		} else if ( p.m_removing && !dir.m_axis_y )
			p.m_target_y = pre_y + s.m_pre_across;

		smooth_tag_step( m, false, now, dt, { }, center );
		if ( s.m_has_pre )
			smooth_tag_step( p, p.m_opacity > 0.01f, now, dt, opts.m_drive_by ? drive_by_dir( dir ) : dir, center );

		const float main_x = std::round( m.m_x + 0.2f );
		push( false, ImVec2( main_x, std::round( m.m_y ) ), main_text, color, shadow_alpha );

		if ( s.m_has_pre ) {
			const float pre_x = p.m_removing || stacked ? std::round( p.m_x + 0.2f ) : main_x + std::round( main_size.x + p.m_x );
			if ( p.m_opacity > 0.01f )
				push( true, ImVec2( pre_x, std::round( p.m_y ) ), p.m_text, ImColor( color.Value.x, color.Value.y, color.Value.z, color.Value.w * p.m_opacity ),
				      shadow_alpha * p.m_opacity );

			if ( p.m_removing && p.m_opacity < 0.02f ) {
				s.m_has_pre = false;
				n_indicators::dbg( "[spd] %s gone", anim_key );
			}
		}

		return;
	}

	if ( mito ) {
		st.m_show = mig::FadeStep( st.m_show, show_pre, dt, mig::SplitSpeed( 4.f, pre_size.x, fs ) );
		st.m_slot = mig::Follow( st.m_slot, mig::EaseOut( st.m_show ), dt, mig::kSlotRate );

		const bool pre_on = !( st.m_show <= 0.001f && st.m_slot <= 0.002f );
		if ( !pre_on )
			st.m_slot = 0.f;

		const auto frame = std::make_shared< mito_frame_t >( );
		mito_frame_t& f  = *frame;
		f.m_font         = font;
		f.m_fs           = fs;
		f.m_axis_x       = !stacked;
		f.m_blur         = shadow.m_blur;
		f.m_squash       = style == indicator_style_squash;
		f.m_off          = ImVec2( shadow.m_off_x, shadow.m_off_y );
		f.m_ring_px      = shadow.m_outline_px;

		const ImU32 col       = color;
		const ImU32 shade_col = shadow.m_on ? shadow_u32( shadow.m_color, shadow_alpha ) : 0u;
		const ImU32 ring_col  = shadow.m_outline ? shadow_u32( shadow.m_outline_color, color.Value.w ) : 0u;

		const bool pre_first = opts.m_pre_layout == pre_layout_above;
		if ( pre_on && pre_first )
			mito_add_ent( f, pre_value.c_str( ), col, shade_col, color.Value.x, color.Value.y, color.Value.z, st.m_show, st.m_slot, pfont, pfs, ring_col );
		if ( !solo )
			mito_add_ent( f, main_text.c_str( ), col, shade_col, color.Value.x, color.Value.y, color.Value.z, 1.f, 1.f, nullptr, 0.f, ring_col );
		if ( pre_on && !pre_first )
			mito_add_ent( f, pre_value.c_str( ), col, shade_col, color.Value.x, color.Value.y, color.Value.z, st.m_show, st.m_slot, pfont, pfs, ring_col );

		if ( !stacked ) {
			mito_layout_row( f, pfont->CalcTextSizeA( pfs, FLT_MAX, 0.f, " " ).x, y );
			if ( pre_on && f.m_n > 1 )
				f.m_ents[ 1 ].m_pos.y = std::floor( pre_y );
		} else {
			for ( int i = 0; i < f.m_n; ++i ) {
				mito_ent_t& e  = f.m_ents[ i ];
				const bool pre = pre_on && i == ( pre_first || solo ? 0 : 1 );
				const float ey = !pre ? y : pre_first ? y - e.m_size.y * e.m_anim : y + main_size.y * e.m_anim;
				e.m_pos        = ImVec2( std::floor( ( W - e.m_size.x ) * 0.5f ), std::floor( ey ) );
			}
		}
		mitosis_queue( frame );
		return;
	}

	if ( style == indicator_style_kamidere ) {
		speed_kami_t& k = st.m_kami;
		kami_touch( k );

		const float real   = real_time( );
		const float rate   = opts.m_kami_glide ? kami_rate( dt ) : 1.f;
		const c_color tint = GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color );
		const auto tint_at = [ & ]( const float a ) { return static_cast< ImU32 >( shadow_at( tint, a ).get_u32( ) ); };
		const auto ease    = [ & ]( float& v, const float to ) { v += ( to - v ) * rate; };

		const bool first = !k.m_init;
		k.m_init         = true;
		if ( first ) {
			k.m_main_w = main_size.x;
			k.m_pre_w  = pre_size.x;
		}
		ease( k.m_pre_a, show_pre ? 1.f : 0.f );
		ease( k.m_main_w, main_size.x );
		ease( k.m_pre_w, pre_size.x );

		const bool pre_on = k.m_pre_a > 0.01f;
		const float tx    = W * 0.5f - ( k.m_main_w + ( pre_on && !stacked ? k.m_pre_w : 0.f ) ) * 0.5f;
		if ( first )
			k.m_x = tx;
		ease( k.m_x, tx );

		const float tpx = stacked ? W * 0.5f - k.m_pre_w * 0.5f : k.m_x + k.m_main_w;
		if ( first )
			k.m_pre_x = tpx;
		ease( k.m_pre_x, tpx );

		if ( opts.m_took_off )
			k.m_ghosts.push_back( { main_text, pre_on ? pre_text : std::string( ), real, k.m_x, k.m_pre_x } );

		const float rise = 15.f * scale;
		std::erase_if( k.m_ghosts, [ & ]( const speed_ghost_t& g ) { return real - g.m_born < 0.f || real - g.m_born >= k_kami_ghost_life; } );
		for ( speed_ghost_t& g : k.m_ghosts ) {
			const float age = real - g.m_born;
			ease( g.m_x, k.m_x );
			ease( g.m_pre_x, k.m_pre_x );
			if ( !g.m_main.empty( ) )
				kami_ghost_draw( font, fs, g.m_main, ImVec2( std::round( g.m_x ) + 1.f, y + 1.f ), age, rise );
			if ( !g.m_pre.empty( ) )
				kami_ghost_draw( pfont, pfs, g.m_pre, ImVec2( std::round( g.m_pre_x ) + 1.f, pre_y + 1.f ), age, rise );
		}

		if ( !solo )
			push_label( font, fs, ImVec2( std::round( k.m_x ), y ), main_text, color, tint_at( shadow_alpha ), shadow );
		if ( pre_on )
			push_label( pfont, pfs, ImVec2( std::round( k.m_pre_x ), pre_y ), pre_text, ImColor( color.Value.x, color.Value.y, color.Value.z, color.Value.w * k.m_pre_a ),
			            tint_at( shadow_alpha * k.m_pre_a ), shadow );
		return;
	}

	float pre_alpha = show_pre ? 1.f : 0.f;
	if ( style != indicator_style_static ) {
		ImAnimationHelper pre_speed_animation = ImAnimationHelper( HASH_RT( anim_key ), dt );
		pre_speed_animation.Update( 3.f, show_pre ? 3.f : -3.f );
		pre_alpha = pre_speed_animation.AnimationData->second;
	}

	const ImColor pre_color = ImColor( color.Value.x, color.Value.y, color.Value.z, color.Value.w * pre_alpha );

	if ( stacked ) {
		push( false, ImVec2( ( W - main_size.x ) / 2.f, y ), main_text, color, shadow_alpha );
		if ( pre_alpha > 0.f )
			push( true, ImVec2( pre_centre_x, pre_y ), pre_text, pre_color, shadow_alpha * pre_alpha );
		return;
	}

	const float total_x = main_size.x + pre_size.x * pre_alpha;
	const float start_x = ( W - total_x ) / 2.f;

	push( false, ImVec2( start_x, y ), main_text, color, shadow_alpha );

	if ( pre_alpha > 0.f )
		push( true, ImVec2( start_x + main_size.x, pre_y ), pre_text, pre_color, shadow_alpha * pre_alpha );
}

/* take off edge per snapshot seq: one render frame sees it once even if paint published twice */
static bool took_off_edge( const snapshot_t& snap, unsigned& seen )
{
	const bool edge = snap.m_takeoff_seq != seen;
	seen            = snap.m_takeoff_seq;
	return edge;
}

static void velocity( const snapshot_t& snap )
{
	static unsigned s_seen = 0;
	const bool took_off    = took_off_edge( snap, s_seen );
	const bool on_ground   = snap.m_on_ground;
	const int velocity     = snap.m_velocity;

	const int style      = GET_VARIABLE( g_variables.m_velocity_indicator_style, int );
	const bool kamibebra = style == indicator_style_kamibebra;
	const float speed    = snap.m_speed;

	const float blend = std::min( speed / 250.f, 1.f );
	float alpha       = blend;
	if ( kamibebra ) {
		alpha = 1.f;
		if ( GET_VARIABLE( g_variables.m_velocity_indicator_fade_alpha, bool ) ) {
			if ( speed <= 0.f )
				alpha = 0.f;
			else if ( speed < 30.f )
				alpha = std::lerp( 0.f, 0.12f, speed / 30.f );
			else if ( speed < 150.f )
				alpha = std::lerp( 0.12f, 1.f, std::pow( ( speed - 30.f ) / 120.f, 2.8f ) );
		}
	}

	const bool fade_alpha       = GET_VARIABLE( g_variables.m_velocity_indicator_fade_alpha, bool );
	const ImColor blended_color = ImColor::Blend( GET_VARIABLE( g_variables.m_velocity_indicator_color1, c_color ).get_u32( ),
	                                              GET_VARIABLE( g_variables.m_velocity_indicator_color2, c_color ).get_u32( ), blend );

	const ImColor speed_based_color = velocity == snap.m_last_velocity ? GET_VARIABLE( g_variables.m_velocity_indicator_color3, c_color ).get_u32( fade_alpha ? alpha : 1.f )
	                                  : velocity < snap.m_last_velocity ? GET_VARIABLE( g_variables.m_velocity_indicator_color4, c_color ).get_u32( fade_alpha ? alpha : 1.f )
	                                                                    : GET_VARIABLE( g_variables.m_velocity_indicator_color5, c_color ).get_u32( fade_alpha ? alpha : 1.f );

	const bool should_draw_take_off = ( !on_ground || snap.m_pre_window ) && GET_VARIABLE( g_variables.m_velocity_indicator_show_pre_speed, bool );

	const ImColor text_color = GET_VARIABLE( g_variables.m_velocity_indicator_custom_color, bool )
	                               ? ImColor( blended_color.Value.x, blended_color.Value.y, blended_color.Value.z, blended_color.Value.w * ( fade_alpha ? alpha : 1.f ) )
	                               : ImColor( speed_based_color.Value.x, speed_based_color.Value.y, speed_based_color.Value.z, speed_based_color.Value.w );

	const float shadow_alpha = fade_alpha ? alpha : 1.f;

	const float y = g_ctx.m_height - static_cast< float >( GET_VARIABLE( g_variables.m_velocity_indicator_padding, int ) );

	speed_pair( s_velocity_pair, style, "velocity_pre_speed", std::format( "{:d}", velocity ),
	            std::format( "({:d})", kamibebra ? std::min( snap.m_take_off_velocity, 287 ) : snap.m_take_off_velocity ), text_color, shadow_alpha, y,
	            kamibebra ? GET_VARIABLE( g_variables.m_velocity_indicator_show_pre_speed, bool ) && !on_ground : should_draw_take_off,
	            shadow_opts_of( GET_VARIABLE( g_variables.m_velocity_indicator_shadow, bool ), GET_VARIABLE( g_variables.m_velocity_indicator_shadow_blur, float ),
	                            GET_VARIABLE( g_variables.m_velocity_indicator_shadow_color, c_color ), g_variables.m_velocity_indicator_outline,
	                            g_variables.m_velocity_indicator_outline_color, g_variables.m_velocity_indicator_outline_px,
	                            g_variables.m_velocity_indicator_shadow_x, g_variables.m_velocity_indicator_shadow_y ),
	            GET_VARIABLE( g_variables.m_velocity_indicator_scale, float ),
	            { GET_VARIABLE( g_variables.m_velocity_indicator_pre_layout, int ), GET_VARIABLE( g_variables.m_velocity_indicator_pre_scale, float ),
	              GET_VARIABLE( g_variables.m_velocity_indicator_pre_align, int ), took_off, false, GET_VARIABLE( g_variables.m_velocity_indicator_smooth_origin, int ),
	              GET_VARIABLE( g_variables.m_velocity_indicator_smooth_angle, float ), GET_VARIABLE( g_variables.m_velocity_indicator_smooth_random_angle, bool ),
	              GET_VARIABLE( g_variables.m_velocity_indicator_smooth_drive_by, bool ) } );
}

static void stamina( const snapshot_t& snap )
{
	static unsigned s_seen = 0;
	const bool took_off    = took_off_edge( snap, s_seen );
	const bool on_ground   = snap.m_on_ground;
	const float stamina    = snap.m_stamina;

	const float alpha = std::min( stamina / 40.f, 1.f );

	const ImColor blended_color = ImColor::Blend( GET_VARIABLE( g_variables.m_stamina_indicator_color1, c_color ).get_u32( ),
	                                              GET_VARIABLE( g_variables.m_stamina_indicator_color2, c_color ).get_u32( ), alpha );

	const bool should_draw_take_off = ( !on_ground || snap.m_pre_window ) && GET_VARIABLE( g_variables.m_stamina_indicator_show_pre_speed, bool );

	const bool fade_alpha    = GET_VARIABLE( g_variables.m_stamina_indicator_fade_alpha, bool );
	const ImColor text_color = ImColor( blended_color.Value.x, blended_color.Value.y, blended_color.Value.z, blended_color.Value.w * ( fade_alpha ? alpha : 1.f ) );

	const float shadow_alpha = fade_alpha ? alpha : 1.f;

	const float y = g_ctx.m_height - static_cast< float >( GET_VARIABLE( g_variables.m_stamina_indicator_padding, int ) );

	const int style = GET_VARIABLE( g_variables.m_stamina_indicator_style, int );

	speed_pair( s_stamina_pair, style, "stamina_pre_speed", std::format( "{:.1f}", stamina ), std::format( "({:.1f})", snap.m_take_off_stamina ), text_color,
	            shadow_alpha, y,
	            style == indicator_style_kamibebra ? GET_VARIABLE( g_variables.m_stamina_indicator_show_pre_speed, bool ) && !on_ground : should_draw_take_off,
	            shadow_opts_of( GET_VARIABLE( g_variables.m_stamina_indicator_shadow, bool ), GET_VARIABLE( g_variables.m_stamina_indicator_shadow_blur, float ),
	                            GET_VARIABLE( g_variables.m_stamina_indicator_shadow_color, c_color ), g_variables.m_stamina_indicator_outline,
	                            g_variables.m_stamina_indicator_outline_color, g_variables.m_stamina_indicator_outline_px, g_variables.m_stamina_indicator_shadow_x,
	                            g_variables.m_stamina_indicator_shadow_y ),
	            GET_VARIABLE( g_variables.m_stamina_indicator_scale, float ),
	            { GET_VARIABLE( g_variables.m_stamina_indicator_pre_layout, int ), GET_VARIABLE( g_variables.m_stamina_indicator_pre_scale, float ),
	              GET_VARIABLE( g_variables.m_stamina_indicator_pre_align, int ), took_off, false, GET_VARIABLE( g_variables.m_stamina_indicator_smooth_origin, int ),
	              GET_VARIABLE( g_variables.m_stamina_indicator_smooth_angle, float ), false, GET_VARIABLE( g_variables.m_stamina_indicator_smooth_drive_by, bool ) } );
}

/* grimv5 units indicator, last landed jump. shown while the menu is open, for placing */
static void units( const snapshot_t& snap )
{
	const bool show = g_menu.m_opened || ( snap.m_units_time >= 0.f && real_time( ) - snap.m_units_time < GET_VARIABLE( g_variables.m_units_indicator_stay, float ) );

	const std::string text = GET_VARIABLE( g_variables.m_units_indicator_vertical, bool ) && std::fabs( snap.m_units_vert ) >= 1.f
	                             ? std::format( "{:.0f} Units ({:+.0f} Vert)", snap.m_units, snap.m_units_vert )
	                             : std::format( "{:.0f} Units", snap.m_units );

	static std::string s_last_text;
	static bool s_was_show = false;
	const bool fresh       = show && ( !s_was_show || text != s_last_text );
	s_was_show             = show;
	if ( show )
		s_last_text = text;

	const c_color& c = GET_VARIABLE( g_variables.m_units_indicator_color, c_color );
	speed_pair( s_units_pair, GET_VARIABLE( g_variables.m_units_indicator_style, int ), "units_label", std::string( ), s_last_text, ImColor( c.get_u32( ) ), 1.f,
	            g_ctx.m_height - static_cast< float >( GET_VARIABLE( g_variables.m_units_indicator_padding, int ) ), show,
	            shadow_opts_of( GET_VARIABLE( g_variables.m_units_indicator_shadow, bool ), GET_VARIABLE( g_variables.m_units_indicator_shadow_blur, float ),
	                            GET_VARIABLE( g_variables.m_units_indicator_shadow_color, c_color ), g_variables.m_units_indicator_outline,
	                            g_variables.m_units_indicator_outline_color, g_variables.m_units_indicator_outline_px, g_variables.m_units_indicator_shadow_x,
	                            g_variables.m_units_indicator_shadow_y ),
	            GET_VARIABLE( g_variables.m_units_indicator_scale, float ),
	            { pre_layout_below, 1.f, pre_align_bottom, fresh, false, GET_VARIABLE( g_variables.m_units_indicator_smooth_origin, int ),
	              GET_VARIABLE( g_variables.m_units_indicator_smooth_angle, float ), GET_VARIABLE( g_variables.m_units_indicator_smooth_random_angle, bool ),
	              GET_VARIABLE( g_variables.m_units_indicator_smooth_drive_by, bool ) } );
}

static_assert( n_shot_bar::k_default == indicator_style_default && n_shot_bar::k_static == indicator_style_static && n_shot_bar::k_smooth == indicator_style_smooth &&
                   n_shot_bar::k_mitosis == indicator_style_mitosis && n_shot_bar::k_kamidere == indicator_style_kamidere &&
                   n_shot_bar::k_squash == indicator_style_squash && n_shot_bar::k_kamibebra == indicator_style_kamibebra,
               "shot bar style ids = e_indicator_style" );
static_assert( n_shot_bar::k_ghost_life == k_kami_ghost_life, "shot bar ghosts live as long as kami text ghosts" );

struct shot_bar_paint_t {
	ImVec2 m_a = { }, m_b = { };
	float m_fill = 1.f, m_round = 0.f;
	ImU32 m_fg = 0u, m_bg = 0u, m_shadow = 0u, m_ring = 0u;
	ImU32 m_fg2   = 0u;
	int m_grad    = n_shot_bar::k_grad_off;
	ImVec2 m_off  = { 1.f, 1.f };
	float m_blur  = 0.f;
	int m_ring_px = 0;
	float m_bebra_a = 0.f;
	ImVec2 m_ghost_a[ n_shot_bar::k_max_ghosts ] = { }, m_ghost_b[ n_shot_bar::k_max_ghosts ] = { };
	ImU32 m_ghost_col[ n_shot_bar::k_max_ghosts ] = { };
	int m_n_ghosts = 0;
};

static void shot_bar_paint( ImDrawList* dl, const shot_bar_paint_t& p )
{
	const auto rect = [ & ]( const float dx, const float dy, const float e, const ImU32 col, const float round ) {
		dl->AddRectFilled( ImVec2( p.m_a.x + dx - e, p.m_a.y + dy - e ), ImVec2( p.m_b.x + dx + e, p.m_b.y + dy + e ), col, round );
	};

	for ( int i = 0; i < p.m_n_ghosts; ++i )
		dl->AddRectFilled( p.m_ghost_a[ i ], p.m_ghost_b[ i ], p.m_ghost_col[ i ], p.m_round );

	if ( p.m_bebra_a > 0.f ) {
		rect( 1.f, 1.f, 0.f, IM_COL32( 0, 0, 0, static_cast< int >( p.m_bebra_a * 255.f ) ), p.m_round );
		rect( 2.f, 2.f, 0.f, IM_COL32( 0, 0, 0, static_cast< int >( p.m_bebra_a * 0.25f * 255.f ) ), p.m_round );
	}

	if ( p.m_shadow & IM_COL32_A_MASK ) {
		if ( p.m_blur <= 0.f )
			rect( p.m_off.x, p.m_off.y, 0.f, p.m_shadow, p.m_round );
		else {
			/* ponytail: stacked grown rects, not a real gaussian like soft_text. swap to soft_picture if it looks banded */
			const int n       = std::clamp( static_cast< int >( std::ceil( p.m_blur ) ), 1, 12 );
			const float a     = static_cast< float >( ( p.m_shadow >> IM_COL32_A_SHIFT ) & 0xFFu ) / static_cast< float >( n );
			const ImU32 layer = ( p.m_shadow & ~IM_COL32_A_MASK ) | ( static_cast< ImU32 >( std::max( a, 1.f ) ) << IM_COL32_A_SHIFT );
			for ( int i = n; i >= 1; --i ) {
				const float e = p.m_blur * static_cast< float >( i ) / static_cast< float >( n );
				rect( p.m_off.x, p.m_off.y, e, layer, p.m_round + e );
			}
		}
	}

	if ( p.m_ring_px > 0 && ( p.m_ring & IM_COL32_A_MASK ) ) {
		const float h = static_cast< float >( p.m_ring_px ) * 0.5f;
		dl->AddRect( ImVec2( p.m_a.x - h, p.m_a.y - h ), ImVec2( p.m_b.x + h, p.m_b.y + h ), p.m_ring, p.m_round > 0.f ? p.m_round + h : 0.f, 0,
		             static_cast< float >( p.m_ring_px ) );
	}

	dl->AddRectFilled( p.m_a, p.m_b, p.m_bg, p.m_round );

	const float fill_x = std::round( p.m_a.x + ( p.m_b.x - p.m_a.x ) * p.m_fill );
	if ( fill_x > p.m_a.x ) {
		const bool grad = p.m_grad == n_shot_bar::k_grad_horizontal || p.m_grad == n_shot_bar::k_grad_vertical;
		dl->PushClipRect( p.m_a, ImVec2( fill_x, p.m_b.y ), true );
		const int v0 = dl->VtxBuffer.Size;
		dl->AddRectFilled( p.m_a, p.m_b, grad ? IM_COL32_WHITE : p.m_fg, p.m_round );
		dl->PopClipRect( );

		if ( grad ) {
			const bool horizontal = p.m_grad == n_shot_bar::k_grad_horizontal;
			const float o         = horizontal ? p.m_a.x : p.m_a.y;
			const float len       = std::max( horizontal ? p.m_b.x - p.m_a.x : p.m_b.y - p.m_a.y, 1.f );
			for ( ImDrawVert* v = dl->VtxBuffer.Data + v0; v < dl->VtxBuffer.Data + dl->VtxBuffer.Size; ++v ) {
				const ImU32 c = n_shot_bar::lerp_rgba( p.m_fg, p.m_fg2, ( ( horizontal ? v->pos.x : v->pos.y ) - o ) / len );
				const ImU32 a = ( ( c >> IM_COL32_A_SHIFT ) & 0xFFu ) * ( ( v->col >> IM_COL32_A_SHIFT ) & 0xFFu ) / 255u;
				v->col        = ( c & ~IM_COL32_A_MASK ) | ( a << IM_COL32_A_SHIFT );
			}
		}
	}
}

/* m_flVelocityModifier after a hit ( 1 = full speed ). full bar = full speed again, shown only while slowed */
static void shot_stamina( const snapshot_t& snap )
{
	static n_shot_bar::state_t s_bar;

	const int style  = GET_VARIABLE( g_variables.m_shot_stamina_indicator_style, int );
	const int origin = GET_VARIABLE( g_variables.m_shot_stamina_indicator_smooth_origin, int );
	const float real = real_time( );
	n_shot_bar::step( s_bar, style, snap.m_velocity_modifier, snap.m_alive, real, ImGui::GetIO( ).DeltaTime, origin == smooth_origin_center,
	                  GET_VARIABLE( g_variables.m_shot_stamina_indicator_smooth_drive_by, bool ) );
	if ( !n_shot_bar::visible( s_bar ) )
		return;

	const float H      = g_ctx.m_height;
	const float base_w = static_cast< float >( std::max( GET_VARIABLE( g_variables.m_shot_stamina_indicator_width, int ), 1 ) );
	const float base_h = static_cast< float >( std::max( GET_VARIABLE( g_variables.m_shot_stamina_indicator_height, int ), 1 ) );
	float w            = base_w * std::max( s_bar.m_grow, 0.f );
	float h            = base_h;
	if ( style == indicator_style_squash ) {
		const float k = n_shot_bar::punch( s_bar.m_punch_age );
		h *= 1.f + 0.8f * k;
		w *= 1.f - 0.12f * k;
	}

	ImVec2 slide( 0.f, 0.f );
	if ( style == indicator_style_smooth && s_bar.m_off != 0.f ) {
		const slide_dir_t d = slide_dir( origin, smooth_origin_bottom, GET_VARIABLE( g_variables.m_shot_stamina_indicator_smooth_angle, float ) );
		const float run     = d.m_axis_y ? k_smooth_spawn_drop * ( H > 0.f ? H / 1080.f : 1.f ) : base_w + k_smooth_spawn_drop;
		slide               = ImVec2( d.m_ux * run * s_bar.m_off, d.m_uy * run * s_bar.m_off );
	}

	const float mid_y = H - static_cast< float >( GET_VARIABLE( g_variables.m_shot_stamina_indicator_padding, int ) ) + base_h * 0.5f;
	shot_bar_paint_t p{ };
	p.m_a    = ImVec2( std::round( g_ctx.m_width * 0.5f - w * 0.5f + slide.x ), std::round( mid_y - h * 0.5f + slide.y ) );
	p.m_b    = ImVec2( p.m_a.x + std::round( w ), p.m_a.y + std::max( std::round( h ), 1.f ) );
	p.m_fill = std::clamp( s_bar.m_fill, 0.f, 1.f );

	const bool kami      = style == indicator_style_kamidere;
	const bool kamibebra = style == indicator_style_kamibebra;
	const float half     = std::floor( ( p.m_b.y - p.m_a.y ) * 0.5f );
	const int round      = GET_VARIABLE( g_variables.m_shot_stamina_indicator_rounding, int );
	p.m_round            = std::min( round > 0 ? static_cast< float >( round ) : kamibebra ? half : 0.f, half );

	const float alpha        = std::clamp( s_bar.m_alpha, 0.f, 1.f );
	const c_color& fg        = GET_VARIABLE( g_variables.m_shot_stamina_indicator_color, c_color );
	const c_color& kami_tint = GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color );
	p.m_grad                 = GET_VARIABLE( g_variables.m_shot_stamina_indicator_gradient, int );
	p.m_fg                   = shadow_u32( fg, alpha );
	p.m_fg2                  = shadow_u32( GET_VARIABLE( g_variables.m_shot_stamina_indicator_color2, c_color ), alpha );
	if ( p.m_grad == n_shot_bar::k_grad_speed )
		p.m_fg = n_shot_bar::lerp_rgba( p.m_fg, p.m_fg2, s_bar.m_fill );
	p.m_bg = shadow_u32( GET_VARIABLE( g_variables.m_shot_stamina_indicator_bg_color, c_color ), alpha );

	const shadow_opts_t shadow = shadow_opts_of(
		GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow, bool ), GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow_blur, float ),
		GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow_color, c_color ), g_variables.m_shot_stamina_indicator_outline,
		g_variables.m_shot_stamina_indicator_outline_color, g_variables.m_shot_stamina_indicator_outline_px, g_variables.m_shot_stamina_indicator_shadow_x,
		g_variables.m_shot_stamina_indicator_shadow_y );
	if ( shadow.m_on ) {
		p.m_shadow = shadow_u32( kami ? kami_tint : shadow.m_color, alpha );
		p.m_off    = ImVec2( shadow.m_off_x, shadow.m_off_y );
		p.m_blur   = shadow.m_blur;
	} else if ( kamibebra )
		p.m_bebra_a = ( 200.f / 255.f ) * fg.base< e_color_type::color_type_a >( ) * alpha;
	if ( shadow.m_outline ) {
		p.m_ring    = shadow_u32( shadow.m_outline_color, alpha );
		p.m_ring_px = shadow.m_outline_px;
	}

	const float bar_w = p.m_b.x - p.m_a.x;
	for ( int i = 0; i < s_bar.m_n_ghosts; ++i ) {
		const float t      = std::clamp( ( real - s_bar.m_ghosts[ i ].m_born ) / n_shot_bar::k_ghost_life, 0.f, 1.f );
		const float rise   = std::round( 15.f * t );
		p.m_ghost_a[ i ]   = ImVec2( p.m_a.x + 1.f, p.m_a.y + 1.f - rise );
		p.m_ghost_b[ i ]   = ImVec2( p.m_a.x + 1.f + std::round( bar_w * s_bar.m_ghosts[ i ].m_fill ), p.m_b.y + 1.f - rise );
		p.m_ghost_col[ i ] = shadow_u32( kami_tint, 1.f - t );
	}
	p.m_n_ghosts = s_bar.m_n_ghosts;

	s_q.emplace_back( [ p ]( ImDrawList* dl ) { shot_bar_paint( dl, p ); } );
}

struct graph_sample_t {
	float m_speed;
	bool m_take_off;
};

static std::deque< graph_sample_t > s_graph;
static int s_graph_tick    = 0;
static bool s_graph_ground = true;
static float s_graph_top   = 300.f;

static void velocity_graph( const snapshot_t& snap )
{
	if ( !GET_VARIABLE( g_variables.m_velocity_graph, bool ) || !snap.m_alive ) {
		s_graph.clear( );
		return;
	}

	const bool on_ground = snap.m_on_ground;
	const int length     = std::clamp( GET_VARIABLE( g_variables.m_velocity_graph_length, int ), 2, 2048 );
	const int tick       = snap.m_tick;
	const float now      = snap.m_speed;

	if ( tick < s_graph_tick || tick - s_graph_tick > length )
		s_graph.clear( );

	const int add = s_graph.empty( ) ? 1 : tick - s_graph_tick;
	for ( int i = 0; i < add; ++i )
		s_graph.push_back( { now, i == add - 1 && s_graph_ground && !on_ground } );
	if ( add > 0 ) {
		s_graph_tick   = tick;
		s_graph_ground = on_ground;
	}
	while ( static_cast< int >( s_graph.size( ) ) > length )
		s_graph.pop_front( );

	const float width  = static_cast< float >( std::max( GET_VARIABLE( g_variables.m_velocity_graph_width, int ), 10 ) );
	const float height = static_cast< float >( std::max( GET_VARIABLE( g_variables.m_velocity_graph_height, int ), 5 ) );
	const float left   = std::round( g_ctx.m_width * 0.5f + GET_VARIABLE( g_variables.m_velocity_graph_offset_x, int ) - width * 0.5f );
	const float base_y = std::round( g_ctx.m_height - static_cast< float >( GET_VARIABLE( g_variables.m_velocity_graph_position, int ) ) );
	const float step   = width / static_cast< float >( length - 1 );

	float top = GET_VARIABLE( g_variables.m_velocity_graph_max, float );
	if ( top <= 0.f ) {
		float peak = 300.f;
		for ( const graph_sample_t& g : s_graph )
			peak = std::max( peak, g.m_speed );
		s_graph_top += ( peak - s_graph_top ) * ( 1.f - std::exp( -6.f * ImGui::GetIO( ).DeltaTime ) );
		top = s_graph_top;
	}

	const bool fade_sides = GET_VARIABLE( g_variables.m_velocity_graph_fade_sides, bool );
	const float fade      = GET_VARIABLE( g_variables.m_velocity_graph_fade, float );
	const auto edge_alpha = [ & ]( const float x ) {
		if ( !fade_sides || fade <= 0.f )
			return 1.f;
		const float t = ( x - left ) / width;
		return std::clamp( std::min( t, 1.f - t ) / fade, 0.f, 1.f );
	};

	struct graph_pt_t {
		ImVec2 m_at;
		float m_a;
		int m_speed;
	};
	std::vector< graph_pt_t > pts;
	pts.reserve( s_graph.size( ) );
	const int count  = static_cast< int >( s_graph.size( ) );
	const int smooth = std::clamp( GET_VARIABLE( g_variables.m_velocity_graph_smooth, int ), 0, 64 );
	std::vector< double > sum( count + 1, 0.0 );
	for ( int i = 0; i < count; ++i )
		sum[ i + 1 ] = sum[ i ] + s_graph[ i ].m_speed;
	for ( int i = 0; i < count; ++i ) {
		/* trailing mean: drawn points never shift while the graph scrolls */
		const int lo      = std::max( i - smooth, 0 );
		const float speed = static_cast< float >( ( sum[ i + 1 ] - sum[ lo ] ) / ( i + 1 - lo ) );
		const float x     = left + width - static_cast< float >( count - 1 - i ) * step;
		const float y     = base_y - std::min( speed / top, 1.f ) * height;
		pts.push_back( { ImVec2( x, y ), edge_alpha( x ), static_cast< int >( std::round( speed ) ) } );
	}

	const ImVec4 line      = GET_VARIABLE( g_variables.m_velocity_graph_color, c_color ).get_vec4( );
	const ImVec4 gain      = GET_VARIABLE( g_variables.m_velocity_graph_color_gain, c_color ).get_vec4( );
	const ImVec4 loss      = GET_VARIABLE( g_variables.m_velocity_graph_color_loss, c_color ).get_vec4( );
	const ImVec4 fill      = GET_VARIABLE( g_variables.m_velocity_graph_fill_color, c_color ).get_vec4( );
	const bool gain_colors = GET_VARIABLE( g_variables.m_velocity_graph_gain_colors, bool );
	const bool fill_on     = GET_VARIABLE( g_variables.m_velocity_graph_fill, bool );
	const bool fill_height = GET_VARIABLE( g_variables.m_velocity_graph_fill_height, bool );
	const float thickness  = std::max( GET_VARIABLE( g_variables.m_velocity_graph_thickness, float ), 0.5f );

	s_q.emplace_back( [ = ]( ImDrawList* dl ) {
		const auto with_a = []( ImVec4 c, const float a ) {
			c.w *= a;
			return ImGui::ColorConvertFloat4ToU32( c );
		};

		if ( fill_on ) {
			const ImVec2 uv  = ImGui::GetFontTexUvWhitePixel( );
			const auto top_a = [ & ]( const graph_pt_t& p ) { return fill_height ? p.m_a * std::clamp( ( base_y - p.m_at.y ) / height, 0.f, 1.f ) : p.m_a; };
			for ( std::size_t i = 1; i < pts.size( ); ++i ) {
				const graph_pt_t& a = pts[ i - 1 ];
				const graph_pt_t& b = pts[ i ];
				/* reserve first: a 16-bit index overflow moves to a new vtx offset and resets _VtxCurrentIdx */
				dl->PrimReserve( 6, 4 );
				const ImDrawIdx idx = static_cast< ImDrawIdx >( dl->_VtxCurrentIdx );
				dl->PrimWriteIdx( idx );
				dl->PrimWriteIdx( static_cast< ImDrawIdx >( idx + 1 ) );
				dl->PrimWriteIdx( static_cast< ImDrawIdx >( idx + 2 ) );
				dl->PrimWriteIdx( idx );
				dl->PrimWriteIdx( static_cast< ImDrawIdx >( idx + 2 ) );
				dl->PrimWriteIdx( static_cast< ImDrawIdx >( idx + 3 ) );
				dl->PrimWriteVtx( a.m_at, uv, with_a( fill, top_a( a ) ) );
				dl->PrimWriteVtx( b.m_at, uv, with_a( fill, top_a( b ) ) );
				dl->PrimWriteVtx( ImVec2( b.m_at.x, base_y ), uv, with_a( fill, 0.f ) );
				dl->PrimWriteVtx( ImVec2( a.m_at.x, base_y ), uv, with_a( fill, 0.f ) );
			}
		}

		for ( std::size_t i = 1; i < pts.size( ); ++i ) {
			const graph_pt_t& a = pts[ i - 1 ];
			const graph_pt_t& b = pts[ i ];
			const ImVec4& c     = !gain_colors || b.m_speed == a.m_speed ? line : b.m_speed > a.m_speed ? gain : loss;
			dl->AddLine( a.m_at, b.m_at, with_a( c, ( a.m_a + b.m_a ) * 0.5f ), thickness );
		}
	} );

	if ( !GET_VARIABLE( g_variables.m_velocity_graph_jump_speeds, bool ) )
		return;

	float fs           = 0.f;
	ImFont* const font = indicator_font( GET_VARIABLE( g_variables.m_velocity_graph_text_scale, float ), fs );
	if ( !font )
		return;

	const ImVec4 text          = GET_VARIABLE( g_variables.m_velocity_graph_text_color, c_color ).get_vec4( );
	const shadow_opts_t shadow = { GET_VARIABLE( g_variables.m_velocity_graph_text_shadow, bool ), 0.f };
	for ( int i = 0; i < count; ++i ) {
		if ( !s_graph[ i ].m_take_off || pts[ i ].m_a <= 0.f )
			continue;
		const std::string label = std::format( "{:d}", static_cast< int >( std::round( s_graph[ i ].m_speed ) ) );
		const ImVec2 size       = font->CalcTextSizeA( fs, FLT_MAX, 0.f, label.c_str( ) );
		ImVec4 c                = text;
		c.w *= pts[ i ].m_a;
		push_label( font, fs, ImVec2( std::round( pts[ i ].m_at.x - size.x * 0.5f ), std::round( pts[ i ].m_at.y - size.y - 2.f ) ), label,
		            ImGui::ColorConvertFloat4ToU32( c ), ImGui::ColorConvertFloat4ToU32( ImVec4( 0.f, 0.f, 0.f, c.w ) ), shadow );
	}
}

void n_indicators::draw( ImDrawList* list, const snapshot_t& snap )
{
	s_q.clear( );
	s_snap = &snap;

	if ( snap.m_local ) {
		if ( GET_VARIABLE( g_variables.m_velocity_indicator, bool ) )
			velocity( snap );

		if ( GET_VARIABLE( g_variables.m_stamina_indicator, bool ) )
			stamina( snap );

		velocity_graph( snap );

		if ( GET_VARIABLE( g_variables.m_units_indicator, bool ) )
			units( snap );

		if ( GET_VARIABLE( g_variables.m_shot_stamina_indicator, bool ) )
			shot_stamina( snap );

		if ( GET_VARIABLE( g_variables.m_key_indicators_enable, bool ) )
			keybind_indicators( snap );
		key_particles( );

		if ( GET_VARIABLE( g_variables.m_key_press_indicator, bool ) )
			key_press( snap );
	}

	for ( auto& f : s_q )
		f( list );
	s_q.clear( );
	s_snap = nullptr;
}
