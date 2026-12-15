#include "world_internal.h"
#include "vp_weather.h"
#include "vp_surface.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

/* visual port 12-07 ( Mori CWorld + velocity scene / removals ): engine post / sky / fog overrides */
namespace
{
	enum e_removal : int { removal_3d_sky = 0, removal_2d_sky, removal_lighting, removal_sky_fog, removal_max };

	/* hooks run on render workers: config only through these, written by snapshot( ) on the game thread */
	struct post_cfg_t {
		std::atomic< int > m_removals{ 0 };
		std::atomic< bool > m_in_game{ false };
		std::atomic< bool > m_fog{ false };
		std::atomic< float > m_fog_density{ .5f }, m_fog_anisotropy{ .5f }, m_fog_distance{ 8000.f };
		std::atomic< float > m_fog_rgb[ 3 ]{ };
		std::atomic< bool > m_bloom{ false }, m_gamma{ false };
		std::atomic< float > m_bloom_intensity{ 0.f }, m_gamma_value{ 2.2f };
		std::atomic< float > m_exposure{ 0.f };
		std::atomic< bool > m_ambient{ false };
		std::atomic< float > m_ambient_rgba[ 4 ]{ };
	};
	post_cfg_t g_post{ };

	enum e_logged : unsigned { logged_bloom = 1, logged_gamma = 2, logged_fog = 4, logged_ambient = 8, logged_lighting = 16, logged_exposure = 32,
		                       logged_sky_fog = 64 };
	std::atomic< unsigned > g_logged{ 0 };
	bool first( const unsigned bit ) { return !( g_logged.fetch_or( bit ) & bit ); }

	/* ---- client UpdateShaderParam 0x18016a960 ( params, murmur2 hash, float4* ) : Mori bloom / gamma ---- */
	using fn_update_param_t = void*( __fastcall* )( void*, std::uint32_t, float* );
	fn_update_param_t o_update_param = nullptr;
	fn_update_param_t g_update_param = nullptr;
	constexpr const char* k_update_param_pattern = "48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC 20 66 0F 6E CA 49 8B F0 66 0F 70 C9 00 8B EA 48 8B F9 45 33 C9 48 8B C1 66 66 0F 1F 84 00 ? ? ? ? 66 0F 6F C1 4C 8D 15 ? ? ? ? ? ? ? ? 0F 50 C8 85 C9 75 ? 41 FF C1 48 83 C0 10 41 83 F9 02 72 ? 48 8B 87 ? ? ? ? 48 85 C0 74 ? 90 48 8D 48 ? 33 D2 66 66 0F 1F 84 00 ? ? ? ? 66 0F 6F C1 ? ? ? ? 44 0F 50 C0 45 85 C0 75 ? FF C2 48 83 C1 10 83 FA 01";

	bool param_override( const std::uint32_t hash, float& out )
	{
		if ( g_post.m_bloom ) {
			const float t = g_post.m_bloom_intensity;
			switch ( hash ) {
			case 0x565EAF76: out = .3f + t * 1.2f; return true; /* BloomScale */
			case 0xBA98A9B0: out = 1.5f - t * 1.2f; return true; /* BloomThreshold */
			case 0x2AE72B37: out = .5f + t * 1.5f; return true; /* BloomThresholdWidth */
			case 0xB692902E: out = .2f + t * .6f; return true; /* BloomStrength */
			case 0x1313A424: out = .1f + t * .4f; return true; /* SkyboxBloomStrength */
			default: break;
			}
		}
		if ( g_post.m_gamma && hash == 0x24470A87 ) {
			const float gamma = g_post.m_gamma_value;
			out = gamma <= 2.2f ? 6.6f - ( gamma - .22f ) * ( 20.f / 9.f ) : 2.2f - ( gamma - 2.2f ) * .45f;
			return true;
		}
		return false;
	}

	void* __fastcall hk_update_param( void* params, const std::uint32_t hash, float* value )
	{
		alignas( 16 ) float own[ 4 ];
		float wanted = 0.f;
		if ( value && !g_ctx.m_unloading && g_post.m_in_game && param_override( hash, wanted ) ) {
			own[ 0 ] = own[ 1 ] = own[ 2 ] = own[ 3 ] = wanted;
			value = own;
			if ( hash == 0x24470A87 ? first( logged_gamma ) : first( logged_bloom ) )
				MESSAGE_INFO( "[vp_world] %s override live ( hash 0x%08X = %.3f )", hash == 0x24470A87 ? "gamma" : "bloom", hash, wanted );
		}
		if ( value && !g_ctx.m_unloading && g_post.m_in_game )
			n_vp_surface::on_shader_param( hash, value );
		return o_update_param( params, hash, value );
	}

	/* ---- engine2 UpdateShaderBool 0x180245ae0 ( combos, hash, int ), ppvec 0x1802458d0 on combos - 0x110 ( engine2 0x1802408a2 ) ---- */
	using fn_shader_bool_t = void*( __fastcall* )( void*, std::uint32_t, int );
	using fn_ppvec_t       = void*( __fastcall* )( void*, std::uint32_t, float* );
	fn_shader_bool_t o_shader_bool = nullptr;
	fn_ppvec_t g_ppvec             = nullptr;

	constexpr std::uint32_t k_direct_lighting = 0x1F900C45; /* "DirectLighting" */
	constexpr std::uint32_t k_tools_vis_mode  = 0xC6767B23; /* "ToolsVisMode" */
	constexpr std::uint32_t k_ambient_color   = 0xFF90C40E; /* "AmbientColor" */

	void seh_ambient( void* combos )
	{
		alignas( 16 ) float color[ 4 ];
		for ( int c = 0; c < 4; c++ )
			color[ c ] = g_post.m_ambient_rgba[ c ];
		__try {
			g_ppvec( static_cast< std::uint8_t* >( combos ) - 0x110, k_ambient_color, color );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void* __fastcall hk_shader_bool( void* combos, const std::uint32_t hash, int value )
	{
		if ( !g_ctx.m_unloading && combos ) {
			if ( hash == k_direct_lighting && ( g_post.m_removals & ( 1 << removal_lighting ) ) ) {
				value = 0;
				if ( first( logged_lighting ) )
					MESSAGE_INFO( "[vp_world] lighting removal live" );
			}
			if ( hash == k_tools_vis_mode && g_post.m_ambient && g_ppvec ) {
				value = 0;
				seh_ambient( combos );
				if ( first( logged_ambient ) )
					MESSAGE_INFO( "[vp_world] ambient color live" );
			}
		}
		return o_shader_bool( combos, hash, value );
	}

	/* ---- scenesystem tonemap update 0x18018d440 ( vt[0] tail ), ( this, double time, ... ); vt[5] 0x18018d400 = set exposure ---- */
	using fn_tonemap_t = void( __fastcall* )( void*, double, void* );
	fn_tonemap_t o_tonemap = nullptr;

	void seh_set_exposure( void* tonemap, const float exposure )
	{
		__try {
			Utils::Memory::CallVMT< void >( tonemap, 5, exposure );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void __fastcall hk_tonemap( void* tonemap, const double time, void* a3 )
	{
		o_tonemap( tonemap, time, a3 );
		const float exposure = g_post.m_exposure;
		if ( exposure <= 0.f || g_ctx.m_unloading || !tonemap )
			return;
		seh_set_exposure( tonemap, exposure );
		if ( first( logged_exposure ) )
			MESSAGE_INFO( "[vp_world] exposure override live ( %.3f )", exposure );
	}

	/* ---- client gradient fog setup 0x180283270 ( params, visible fog volumes ), Mori volumetric fog ---- */
	using fn_setup_fog_t   = void( __fastcall* )( void*, void* );
	using fn_read_combo_t  = int( __fastcall* )( const void*, std::uint32_t, int );
	using fn_write_combo_t = void( __fastcall* )( void*, std::uint32_t, int );
	fn_setup_fog_t o_setup_fog      = nullptr;
	fn_read_combo_t g_read_combo   = nullptr;
	fn_write_combo_t g_write_combo = nullptr;

	constexpr std::uint32_t k_fog_range   = 0x4B01FF63; /* "GradientFogParams" */
	constexpr std::uint32_t k_fog_falloff = 0x0AA49C2A;
	constexpr std::uint32_t k_fog_color   = 0xFBF6448D;
	constexpr std::uint32_t k_fog_enabled = 0x6E0FAD7E;
	constexpr std::size_t k_fog_combos    = 0x110;
	constexpr std::size_t k_fog_combo_key = 0x388;

	/* the fog setup xors old / new combo contributions into the variant key ( client 0x1802834ec ) */
	constexpr std::uint64_t fog_key( const std::uint32_t value )
	{
		std::uint64_t key = ( std::uint64_t{ k_fog_enabled } << 32 ) | value;
		key               = ( key ^ ( key >> 30 ) ) * 0xBF58476D1CE4E5B9ull;
		key               = ( key ^ ( key >> 27 ) ) * 0x94D049BB133111EBull;
		return key ^ ( key >> 31 );
	}
	static_assert( fog_key( 0 ) == 0x4D6BA6A733B53288ull );

	bool seh_fog_apply( std::uint8_t* params )
	{
		__try {
			void* combos       = params + k_fog_combos;
			const int previous = g_read_combo( combos, k_fog_enabled, -1 );
			if ( previous != 0 && previous != 1 )
				return false;
			alignas( 16 ) float range[ 4 ]   = { 0.f, g_post.m_fog_distance, 0.f, 0.f };
			alignas( 16 ) float falloff[ 4 ] = { g_post.m_fog_density, .5f + g_post.m_fog_anisotropy * 8.f, 0.f, 0.f };
			alignas( 16 ) float color[ 4 ]   = { g_post.m_fog_rgb[ 0 ], g_post.m_fog_rgb[ 1 ], g_post.m_fog_rgb[ 2 ], 0.f };
			g_update_param( params, k_fog_range, range );
			g_update_param( params, k_fog_falloff, falloff );
			g_update_param( params, k_fog_color, color );
			if ( previous == 0 ) {
				g_write_combo( combos, k_fog_enabled, 1 );
				*reinterpret_cast< std::uint64_t* >( params + k_fog_combo_key ) ^= fog_key( 0 ) ^ fog_key( 1 );
			}
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void __fastcall hk_setup_fog( void* params, void* volumes )
	{
		o_setup_fog( params, volumes );
		if ( !params || g_ctx.m_unloading || !g_post.m_fog )
			return;
		if ( seh_fog_apply( static_cast< std::uint8_t* >( params ) ) && first( logged_fog ) )
			MESSAGE_INFO( "[vp_world] volumetric fog live" );
	}

	/* ---- materialsystem2 0x1800115d0 material float param lookup ( material, name, fallback ): params +0x20, count +0x18,
	   0x40 stride, name +0x28, value +0. velocity "remove skybox fog" = sky exposure biases to -6, originals kept to put back ---- */
	using fn_float_param_t = float( __fastcall* )( void*, const char*, float );
	fn_float_param_t o_float_param = nullptr;

	struct saved_param_t {
		float* m_value;
		float m_original;
	};
	std::mutex g_sky_fog_mutex;
	std::vector< saved_param_t > g_sky_fog_saved;
	std::atomic< bool > g_sky_fog_dirty{ false };

	/* returns bias params found ( max 4 ), never touches the list ( no C++ objects under __try ) */
	int seh_find_biases( void* material, float** out )
	{
		int found = 0;
		__try {
			const auto base  = reinterpret_cast< std::uintptr_t >( material );
			const int count  = *reinterpret_cast< int* >( base + 0x18 );
			const auto items = *reinterpret_cast< std::uintptr_t* >( base + 0x20 );
			if ( !items || count <= 0 || count > 4096 )
				return 0;
			for ( int i = 0; i < count && found < 4; i++ ) {
				const std::uintptr_t item = items + static_cast< std::size_t >( i ) * 0x40;
				const char* name          = *reinterpret_cast< const char** >( item + 0x28 );
				if ( name && ( !std::strcmp( name, "g_flBrightnessExposureBias" ) || !std::strcmp( name, "g_flRenderOnlyExposureBias" ) ) )
					out[ found++ ] = reinterpret_cast< float* >( item );
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
		return found;
	}

	void seh_write( float* at, const float value )
	{
		__try {
			*at = value;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	float __fastcall hk_float_param( void* material, const char* name, const float fallback )
	{
		const bool removing = ( g_post.m_removals & ( 1 << removal_sky_fog ) ) != 0;
		/* switched off mid level: originals go back only into the material being looked up ( alive ), never through stale pointers */
		if ( material && !g_ctx.m_unloading && !removing && g_sky_fog_dirty ) {
			float* biases[ 4 ]{ };
			const int found = seh_find_biases( material, biases );
			if ( found ) {
				std::lock_guard lock( g_sky_fog_mutex );
				for ( int i = 0; i < found; i++ )
					for ( auto it = g_sky_fog_saved.begin( ); it != g_sky_fog_saved.end( ); ++it )
						if ( it->m_value == biases[ i ] ) {
							*biases[ i ] = it->m_original;
							g_sky_fog_saved.erase( it );
							break;
						}
				if ( g_sky_fog_saved.empty( ) )
					g_sky_fog_dirty = false;
			}
		}
		if ( material && !g_ctx.m_unloading && removing ) {
			float* biases[ 4 ]{ };
			const int found = seh_find_biases( material, biases );
			if ( found ) {
				std::lock_guard lock( g_sky_fog_mutex );
				for ( int i = 0; i < found; i++ ) {
					bool known = false;
					for ( const saved_param_t& saved : g_sky_fog_saved )
						known = known || saved.m_value == biases[ i ];
					if ( !known )
						g_sky_fog_saved.push_back( { biases[ i ], *biases[ i ] } );
					*biases[ i ] = -6.f;
				}
				g_sky_fog_dirty = true;
				if ( first( logged_sky_fog ) )
					MESSAGE_INFO( "[vp_world] skybox fog removal live ( %d bias params )", found );
			}
		}
		return o_float_param( material, name, fallback );
	}

	/* off / level end / eject: biases back to the material's own values */
	void sky_fog_restore( )
	{
		if ( !g_sky_fog_dirty.exchange( false ) )
			return;
		std::lock_guard lock( g_sky_fog_mutex );
		for ( const saved_param_t& saved : g_sky_fog_saved )
			seh_write( saved.m_value, saved.m_original );
		g_sky_fog_saved.clear( );
	}

	/* ---- r_draw3dskybox / r_drawskybox ( client bool convars ), Mori 3D / 2D skybox removal ---- */
	struct sky_convar_t {
		const char* m_name;
		CConVar* m_convar = nullptr;
		bool m_looked = false, m_captured = false, m_stored = false;

		void apply( const bool remove )
		{
			if ( !m_looked && Interfaces::pConVar ) {
				m_looked = true;
				m_convar = Interfaces::pConVar->GetConVar( m_name );
				if ( m_convar && m_convar->nType != 0 )
					m_convar = nullptr;
				MESSAGE_INFO( "[vp_world] convar %s %p", m_name, static_cast< void* >( m_convar ) );
			}
			if ( !m_convar )
				return;
			if ( !remove ) {
				if ( m_captured ) {
					m_convar->value.i1 = m_stored;
					m_captured         = false;
				}
				return;
			}
			if ( !m_captured ) {
				m_stored   = m_convar->value.i1;
				m_captured = true;
			}
			m_convar->value.i1 = false;
		}
	};
	sky_convar_t g_draw_3d_sky{ "r_draw3dskybox" };
	sky_convar_t g_draw_sky{ "r_drawskybox" };

	template< class T >
	T scan( const char* module, const char* pattern, const char* what )
	{
		std::uint8_t* hit = Utils::Memory::SignatureScan( module, pattern );
		if ( !hit )
			MESSAGE_ERROR( "[vp_world] pattern missing: %s", what );
		return reinterpret_cast< T >( hit );
	}

	/* ---- old shaders: 3 operands in scenesystem's light constant fills ( 1.42.0.1 ), edited only while on.
	   light 0x1801b1b62 + sun 0x1801afa6a: min roughness floor 0.04 -> 1.0, the highlight spreads out to matte.
	   view 0x1801affb2: cubemap lod scale = face size ( xmm6 ), not mip count ( xmm1 ): reflections read the blurriest mip.
	   r_render_to_cubemap_debug / mat_fullbright are no way in: their ToolsVis shader mode is only loaded with -dev ---- */
	struct code_patch_t {
		std::uint32_t* m_at      = nullptr;
		std::uint32_t m_original = 0, m_flat = 0;
	};
	code_patch_t g_flat_patches[ 3 ]{ };
	bool g_flat_ready = false, g_flat_on = false;

	void flat_setup( )
	{
		const auto one   = scan< std::uint8_t* >( "scenesystem.dll", "00 00 80 3F", "old shaders 1.0f" );
		const auto light = scan< std::uint8_t* >( "scenesystem.dll", "F3 0F 10 05 ? ? ? ? F3 0F 5F 87 10 02 00 00", "old shaders light" );
		const auto sun   = scan< std::uint8_t* >( "scenesystem.dll", "F3 0F 10 25 ? ? ? ? 0F 11 85 60 79 00 00", "old shaders sun" );
		const auto lod   = scan< std::uint8_t* >(
			"scenesystem.dll", "F3 0F 11 B5 50 01 00 00 F3 0F 11 85 58 01 00 00 89 9D 5C 01 00 00 F3 0F 11 8D 54 01 00 00", "old shaders lod" );
		if ( !one || !light || !sun || !lod )
			return;

		/* movss xmm, [ rip + disp32 ]: 8 bytes, disp at +4 */
		const auto load_one = [ & ]( std::uint8_t* at ) {
			auto* const disp = reinterpret_cast< std::uint32_t* >( at + 4 );
			return code_patch_t{ disp, *disp, static_cast< std::uint32_t >( one - ( at + 8 ) ) };
		};
		auto* const modrm   = reinterpret_cast< std::uint32_t* >( lod + 25 );
		g_flat_patches[ 0 ] = load_one( light );
		g_flat_patches[ 1 ] = load_one( sun );
		g_flat_patches[ 2 ] = { modrm, *modrm, ( *modrm & ~0xFFu ) | 0xB5u };
		g_flat_ready        = true;
	}

	void flat_apply( const bool on )
	{
		if ( !g_flat_ready || on == g_flat_on )
			return;
		g_flat_on = on;
		int written = 0;
		for ( const code_patch_t& patch : g_flat_patches ) {
			DWORD old = 0;
			if ( !VirtualProtect( patch.m_at, sizeof( std::uint32_t ), PAGE_EXECUTE_READWRITE, &old ) )
				continue;
			/* render workers may be running this code: one 4-byte store, never byte by byte */
			*const_cast< volatile std::uint32_t* >( patch.m_at ) = on ? patch.m_flat : patch.m_original;
			VirtualProtect( patch.m_at, sizeof( std::uint32_t ), old, &old );
			FlushInstructionCache( GetCurrentProcess( ), patch.m_at, sizeof( std::uint32_t ) );
			written++;
		}
		MESSAGE_INFO( "[vp_world] old shaders %s ( %d of 3 )", on ? "on" : "off", written );
	}

	float clampf( const float value, const float low, const float high, const float fallback )
	{
		return std::isfinite( value ) ? std::clamp( value, low, high ) : fallback;
	}
}

void n_vp_world::setup( )
{
	/* every pattern 1 hit on the installed dlls ( 12-07 scan ) */
	if ( HooksManager::CreateHook( "vp_world UpdateShaderParam", "client.dll", k_update_param_pattern, false, &o_update_param,
	                               reinterpret_cast< void* >( hk_update_param ) ) )
		g_update_param = o_update_param;

	g_ppvec = scan< fn_ppvec_t >( "engine2.dll",
	                              "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 66 0F 6E CA 49 8B F8 66 0F 70 C9 ? 8B F2 48 8B D9 45 33 C9 48 8B C1 66 66 0F 1F "
	                              "84 00 ? ? ? ? 66 0F 6F C1 4C 8D 15 ? ? ? ? 66 0F 76 00 0F 50 C8 85 C9 75 ? 41 FF C1 48 83 C0 ? 41 83 F9 ? 72 ? 48 8B 83",
	                              "SetPostprocessVec" );
	HooksManager::CreateHook( "vp_world UpdateShaderBool", "engine2.dll", "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 66 0F 6E CA 41 8B F8", false,
	                          &o_shader_bool, reinterpret_cast< void* >( hk_shader_bool ) );

	HooksManager::CreateHook( "vp_world SetupTonemap", "scenesystem.dll", "40 53 48 81 EC ? ? ? ? F2 0F 10 51", false, &o_tonemap,
	                          reinterpret_cast< void* >( hk_tonemap ) );

	HooksManager::CreateHook( "vp_world MaterialFloatParam", "materialsystem2.dll", "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 8B 59 20", false,
	                          &o_float_param, reinterpret_cast< void* >( hk_float_param ) );

	/* Mori layout check: the combo / key sites must sit inside the fog builder */
	if ( !g_update_param )
		g_update_param = scan< fn_update_param_t >( "client.dll", k_update_param_pattern, "UpdateShaderParam" );
	g_read_combo  = scan< fn_read_combo_t >( "client.dll", "66 0F 6E CA 4C 8D 1D ? ? ? ? 66 0F 70 C9 00 45 8B D0 4C 8B C9", "fog read combo" );
	g_write_combo = scan< fn_write_combo_t >( "client.dll", "48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC 20 66 0F 6E CA 41 8B F0 66 0F 70 C9 00 8B EA 48 8B F9",
	                                          "fog write combo" );
	const auto target = scan< std::uint8_t* >( "client.dll",
	                                           "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 4C 24 ? 57 41 54 41 55 41 56 41 57 48 83 EC 20 48 63 02", "fog setup" );
	const auto combos = scan< std::uint8_t* >( "client.dll", "4C 8D 8B 10 01 00 00 49 8B C1 8B CD 0F 1F 44 00 00", "fog combos" );
	const auto key    = scan< std::uint8_t* >( "client.dll",
	                                           "45 33 C0 BA 7E AD 0F 6E 49 8B C9 E8 ? ? ? ? 48 B8 88 32 B5 33 A7 A6 6B 4D 48 31 83 88 03 00 00", "fog key" );
	const bool layout = target && target < combos && combos < key && key - target < 0x400;
	if ( layout && g_read_combo && g_write_combo && g_update_param )
		HooksManager::CreateHook( "vp_world SetupFog", "client.dll",
		                          "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 4C 24 ? 57 41 54 41 55 41 56 41 57 48 83 EC 20 48 63 02", false,
		                          &o_setup_fog, reinterpret_cast< void* >( hk_setup_fog ) );
	else
		MESSAGE_ERROR( "[vp_world] volumetric fog off: layout %d read %p write %p param %p", layout, reinterpret_cast< void* >( g_read_combo ),
		               reinterpret_cast< void* >( g_write_combo ), reinterpret_cast< void* >( g_update_param ) );

	flat_setup( );

	MESSAGE_INFO( "[vp_world] setup: param %p bool %p ppvec %p tonemap %p fog %p float param %p", reinterpret_cast< void* >( o_update_param ),
	              reinterpret_cast< void* >( o_shader_bool ), reinterpret_cast< void* >( g_ppvec ), reinterpret_cast< void* >( o_tonemap ),
	              reinterpret_cast< void* >( o_setup_fog ), reinterpret_cast< void* >( o_float_param ) );
}

void n_vp_world::snapshot( )
{
	g_post.m_in_game = n_world::local_pawn( ) != nullptr;

	const auto& removals = GET_VARIABLE( g_variables.m_world_removals, std::vector< bool > );
	int mask             = 0;
	for ( std::size_t i = 0; i < removals.size( ) && i < removal_max; i++ )
		if ( removals[ i ] )
			mask |= 1 << i;
	g_post.m_removals = mask;
	g_draw_3d_sky.apply( mask & ( 1 << removal_3d_sky ) );
	g_draw_sky.apply( mask & ( 1 << removal_2d_sky ) );
	flat_apply( GET_VARIABLE( g_variables.m_old_shaders, bool ) );

	g_post.m_fog = GET_VARIABLE( g_variables.m_volumetric_fog, bool );
	if ( g_post.m_fog ) {
		const c_color color     = GET_VARIABLE( g_variables.m_volumetric_fog_color, c_color );
		g_post.m_fog_density    = clampf( GET_VARIABLE( g_variables.m_volumetric_fog_density, float ), 0.f, 1.f, .5f );
		g_post.m_fog_anisotropy = clampf( GET_VARIABLE( g_variables.m_volumetric_fog_anisotropy, float ), 0.f, 1.f, .5f );
		g_post.m_fog_distance   = clampf( GET_VARIABLE( g_variables.m_volumetric_fog_distance, float ), 500.f, 20000.f, 8000.f );
		g_post.m_fog_rgb[ 0 ]   = color.base< color_type_r >( );
		g_post.m_fog_rgb[ 1 ]   = color.base< color_type_g >( );
		g_post.m_fog_rgb[ 2 ]   = color.base< color_type_b >( );
	}

	g_post.m_bloom_intensity = clampf( GET_VARIABLE( g_variables.m_engine_bloom_intensity, float ), 0.f, 3.f, 0.f );
	g_post.m_bloom           = GET_VARIABLE( g_variables.m_engine_bloom, bool );
	g_post.m_gamma_value     = clampf( GET_VARIABLE( g_variables.m_engine_gamma_value, float ), .22f, 6.6f, 2.2f );
	g_post.m_gamma           = GET_VARIABLE( g_variables.m_engine_gamma, bool );

	/* Mori exposure: percent of 1.0, 0 = 1.0. night mode ( velocity's -4 * darkness bias, its hashes are gone ) = 2^bias on top */
	float exposure = 0.f;
	if ( GET_VARIABLE( g_variables.m_engine_exposure, bool ) ) {
		const float percent = clampf( GET_VARIABLE( g_variables.m_engine_exposure_value, float ), 0.f, 300.f, 100.f );
		exposure            = percent == 0.f ? 1.f : percent / 100.f;
	}
	if ( GET_VARIABLE( g_variables.m_nightmode, bool ) )
		exposure = ( exposure > 0.f ? exposure : 1.f ) * std::exp2( -4.f * clampf( GET_VARIABLE( g_variables.m_nightmode_darkness, float ), 0.f, 1.f, .5f ) );
	g_post.m_exposure = exposure;

	if ( GET_VARIABLE( g_variables.m_ambient_light, bool ) ) {
		const c_color color    = GET_VARIABLE( g_variables.m_ambient_light_color, c_color );
		const float intensity  = clampf( GET_VARIABLE( g_variables.m_ambient_light_intensity, float ), 0.f, 4.f, 1.f );
		g_post.m_ambient_rgba[ 0 ] = color.base< color_type_r >( ) * intensity;
		g_post.m_ambient_rgba[ 1 ] = color.base< color_type_g >( ) * intensity;
		g_post.m_ambient_rgba[ 2 ] = color.base< color_type_b >( ) * intensity;
		g_post.m_ambient_rgba[ 3 ] = color.base< color_type_a >( );
		g_post.m_ambient           = true;
	} else
		g_post.m_ambient = false;
}

bool n_vp_world::sky_2d_removed( ) { return !g_ctx.m_unloading && ( g_post.m_removals & ( 1 << removal_2d_sky ) ); }

void n_vp_world::restore( )
{
	g_post.m_removals = 0;
	g_draw_3d_sky.apply( false );
	g_draw_sky.apply( false );
	flat_apply( false );
	sky_fog_restore( );
}

void n_vp_world::level_shutdown( )
{
	sky_fog_restore( );
	g_logged = 0;
}
