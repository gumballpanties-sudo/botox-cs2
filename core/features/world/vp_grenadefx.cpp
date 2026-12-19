#include "vp_grenadefx.h"
#include "vp_grenadefx_inferno.h"
#include "vp_grenadefx_he.h"
#include "world_internal.h"
#include "../materials/materials.h"
#include "../view/view.h"
#include "../hud/hud.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

/* amphs features/world/impl/grenade_colors.cpp. RE on the installed client ( 12-14 ):
   - C_Inferno vtable slot 249 = effect name getter ( cmp [ rcx + 1A4Ch ] / lea molotov / lea incendiary ), found by scan like amphs
   - effect CUtlReference at C_Inferno + 10B8h, pointer + 10C8h ( client 0x180d4c528 writes it after calling slot 249 )
   - effect + 20h = CParticleCollection, vfunc 17 = SetControlPoint ( cp, const Vector* ) ( client 0x18189d600, particles 0x180036560 )
   - resourcesystem CResourceSystem vtable [ 40 ] = load ( amphs resource_system_load pattern ), it calls [ 51 ] status ( 3 = loaded ) and
     [ 79 ] binding ( name, 0 ) itself; binding + 0 = data, binding + 20h = strong ref count ( status 0x180017330 reads it )
   - materials/dev/smoke_volume.vmat precache entry { name, ?, &handle } is filled at runtime ( client 0x1800f4f4f ), handle slot in .data */
namespace
{
	using steady = std::chrono::steady_clock;

	template< class T >
	bool seh_read( const std::uintptr_t at, T& out )
	{
		__try {
			out = *reinterpret_cast< const T* >( at );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	template< class T >
	T rd( const std::uintptr_t at, const T fallback = T{ } )
	{
		T value{ };
		return at && seh_read( at, value ) ? value : fallback;
	}

	template< class T >
	bool wr( const std::uintptr_t at, const T value )
	{
		__try {
			*reinterpret_cast< T* >( at ) = value;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	struct module_t {
		std::uintptr_t m_base = 0, m_end = 0;
		bool has( const std::uintptr_t at ) const { return at >= m_base && at < m_end; }
	};

	module_t module_range( const char* name )
	{
		const auto base = reinterpret_cast< std::uintptr_t >( GetModuleHandleA( name ) );
		if ( !base )
			return { };
		const auto* dos = reinterpret_cast< const IMAGE_DOS_HEADER* >( base );
		const auto* nt  = reinterpret_cast< const IMAGE_NT_HEADERS* >( base + dos->e_lfanew );
		return { base, base + nt->OptionalHeader.SizeOfImage };
	}

	bool write_slot( const std::uintptr_t slot, const std::uintptr_t value )
	{
		DWORD old = 0;
		if ( !VirtualProtect( reinterpret_cast< void* >( slot ), sizeof( value ), PAGE_READWRITE, &old ) )
			return false;
		const bool ok = wr( slot, value );
		DWORD dummy = 0;
		VirtualProtect( reinterpret_cast< void* >( slot ), sizeof( value ), old, &dummy );
		return ok;
	}

	bool string_equals( const std::uintptr_t at, const char* expected )
	{
		const std::size_t length = std::strlen( expected ) + 1;
		for ( std::size_t i = 0; i < length; ++i )
			if ( rd< char >( at + i, '\x01' ) != expected[ i ] )
				return false;
		return true;
	}

	std::uintptr_t seh_scan_bytes( const std::uintptr_t begin, const std::uintptr_t end, const char* needle, const std::size_t length, const bool nul_before )
	{
		__try {
			for ( std::uintptr_t p = begin; p + length <= end; ++p )
				if ( !std::memcmp( reinterpret_cast< const void* >( p ), needle, length ) &&
				     ( !nul_before || p == begin || *reinterpret_cast< const char* >( p - 1 ) == '\0' ) )
					return p;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return 0;
	}

	std::uintptr_t seh_scan_qword( const std::uintptr_t begin, const std::uintptr_t end, const std::uintptr_t value )
	{
		__try {
			for ( std::uintptr_t p = ( begin + 7 ) & ~std::uintptr_t{ 7 }; p + 8 <= end; p += 8 )
				if ( *reinterpret_cast< const std::uintptr_t* >( p ) == value )
					return p;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return 0;
	}

	/* RTTI CompleteObjectLocator: sig 1, offset, cd offset, type descriptor rva, hierarchy rva, self rva */
	std::uintptr_t seh_scan_col( const std::uintptr_t base, const std::uintptr_t begin, const std::uintptr_t end, const std::uint32_t td_rva )
	{
		__try {
			for ( std::uintptr_t p = ( begin + 3 ) & ~std::uintptr_t{ 3 }; p + 24 <= end; p += 4 ) {
				const auto* col = reinterpret_cast< const std::uint32_t* >( p );
				if ( col[ 0 ] == 1 && col[ 1 ] == 0 && col[ 3 ] == td_rva && col[ 5 ] == static_cast< std::uint32_t >( p - base ) )
					return p;
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return 0;
	}

	template< class F >
	void for_each_section( const std::uintptr_t base, const F& fn )
	{
		const auto* dos   = reinterpret_cast< const IMAGE_DOS_HEADER* >( base );
		const auto* nt    = reinterpret_cast< const IMAGE_NT_HEADERS* >( base + dos->e_lfanew );
		const auto* first = IMAGE_FIRST_SECTION( nt );
		for ( int i = 0; i < nt->FileHeader.NumberOfSections; ++i )
			if ( fn( first[ i ] ) )
				return;
	}

	/* ---- resource system ( loose files under game\csgo instead of amphs service_read ) ---- */

	struct res_name_t {
		std::uint32_t m_length = 0;
		std::uint32_t m_flags  = 0xc00000c8u;
		std::uint8_t m_data[ 0xc8 ]{ };
		std::uint64_t m_hash = 0;
		std::uint64_t m_type = 0;
	};
	static_assert( offsetof( res_name_t, m_hash ) == 0xd0 && offsetof( res_name_t, m_type ) == 0xd8 );

	constexpr std::uint64_t k_type_vpcf = 'fcpv';
	constexpr int k_rs_load = 40, k_rs_status = 51, k_rs_binding = 79, k_rs_loaded = 3;
	constexpr std::uintptr_t k_binding_refcount = 0x20;

	using fn_init_name_t = void( __fastcall* )( void*, const char* );
	using fn_load_t      = void*( __fastcall* )( void*, void*, const char* );

	struct res_t {
		bool m_tried = false;
		void* m_system = nullptr;
		fn_init_name_t m_init = nullptr;
		fn_load_t m_load = nullptr;
		bool ok( ) const { return m_system && m_init && m_load; }
	};
	res_t g_res{ };

	void* create_interface( const char* module, const char* name )
	{
		const HMODULE handle = GetModuleHandleA( module );
		using fn_t           = void* ( * )( const char*, int* );
		const auto fn        = handle ? reinterpret_cast< fn_t >( GetProcAddress( handle, "CreateInterface" ) ) : nullptr;
		return fn ? fn( name, nullptr ) : nullptr;
	}

	const res_t& res( )
	{
		if ( g_res.m_tried )
			return g_res;
		g_res.m_tried  = true;
		g_res.m_system = create_interface( "resourcesystem.dll", "ResourceSystem013" );
		/* = materials.cpp init name ( client 0x18197e110, 1 hit ) */
		g_res.m_init = reinterpret_cast< fn_init_name_t >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 57 48 83 EC ? 8B 41 ? 48 8D 79" ) );
		/* amphs resource_system_load ( resourcesystem 0x180016980, 1 hit ) = CResourceSystem vtable [ 40 ] */
		void* const load = Utils::Memory::SignatureScan( "resourcesystem.dll", "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B 01" );
		const bool slot_ok = g_res.m_system && load && rd< void* >( rd< std::uintptr_t >( reinterpret_cast< std::uintptr_t >( g_res.m_system ) ) + k_rs_load * 8 ) == load;
		g_res.m_load       = slot_ok ? reinterpret_cast< fn_load_t >( load ) : nullptr;
		MESSAGE_INFO( "[vp_grenadefx] resource system %p init name %p load %p ( vtable 40 %s )", g_res.m_system, reinterpret_cast< void* >( g_res.m_init ), load,
		              slot_ok ? "ok" : "MISMATCH" );
		return g_res;
	}

	bool seh_init_name( const fn_init_name_t init, res_name_t* name, const char* path )
	{
		__try {
			init( name, path );
			name->m_type = k_type_vpcf;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_load( const fn_load_t load, void* system, res_name_t* name )
	{
		__try {
			load( system, name, "" );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_query( void* system, res_name_t* name, int& status, std::uintptr_t& binding )
	{
		__try {
			void** const vt = *static_cast< void*** >( system );
			status          = reinterpret_cast< int( __fastcall* )( void*, res_name_t* ) >( vt[ k_rs_status ] )( system, name );
			binding = status ? reinterpret_cast< std::uintptr_t( __fastcall* )( void*, res_name_t*, int ) >( vt[ k_rs_binding ] )( system, name, 0 ) : 0;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool request_load( const char* path )
	{
		const res_t& r = res( );
		res_name_t name{ };
		return r.ok( ) && seh_init_name( r.m_init, &name, path ) && seh_load( r.m_load, r.m_system, &name );
	}

	/* binding of a loaded vpcf, 0 = still loading ( or failed ) */
	std::uintptr_t loaded_binding( const char* path, bool& fault )
	{
		const res_t& r = res( );
		res_name_t name{ };
		int status             = 0;
		std::uintptr_t binding = 0;
		if ( !r.ok( ) || !seh_init_name( r.m_init, &name, path ) || !seh_query( r.m_system, &name, status, binding ) ) {
			fault = true;
			return 0;
		}
		return status == k_rs_loaded && binding && rd< std::uintptr_t >( binding ) ? binding : 0;
	}

	bool binding_add_ref( const std::uintptr_t binding )
	{
		__try {
			_InterlockedIncrement( reinterpret_cast< volatile long* >( binding + k_binding_refcount ) );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void binding_release_ref( const std::uintptr_t binding )
	{
		__try {
			_InterlockedDecrement( reinterpret_cast< volatile long* >( binding + k_binding_refcount ) );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	/* ---- loose resource files ---- */

	std::filesystem::path game_dir( )
	{
		char path[ MAX_PATH ]{ };
		const HMODULE client = GetModuleHandleA( "client.dll" );
		if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) )
			return { };
		return std::filesystem::path( path ).parent_path( ).parent_path( ).parent_path( );
	}

	bool write_file( const std::filesystem::path& target, const unsigned char* data, const std::size_t size )
	{
		std::error_code error;
		std::filesystem::create_directories( target.parent_path( ), error );
		if ( std::filesystem::file_size( target, error ) == size && !error ) {
			std::ifstream in( target, std::ios::binary );
			std::vector< char > disk( size );
			if ( in.read( disk.data( ), static_cast< std::streamsize >( size ) ) && !std::memcmp( disk.data( ), data, size ) )
				return true;
		}
		std::ofstream out( target, std::ios::binary | std::ios::trunc );
		out.write( reinterpret_cast< const char* >( data ), static_cast< std::streamsize >( size ) );
		out.close( );
		return out.good( );
	}

	template< class E, std::size_t N >
	bool write_entries( const char* tag, const E ( &entries )[ N ], int& state )
	{
		if ( state )
			return state > 0;
		const std::filesystem::path dir = game_dir( );
		bool ok                         = !dir.empty( );
		for ( const E& entry : entries )
			ok = ok && write_file( dir / ( std::string( entry.path ) + "_c" ), entry.data, entry.size );
		state = ok ? 1 : -1;
		MESSAGE_INFO( "[vp_grenadefx] %s files ( %d ) -> %s %s", tag, static_cast< int >( N ), dir.string( ).c_str( ), ok ? "ok" : "WRITE FAILED" );
		return ok;
	}

	int g_inferno_files = 0, g_he_files = 0;

	/* ---- particles.dll schema ( botox SchemaManager covers client / engine2 only ) ---- */

	std::uint32_t seh_schema_field( const char* module, const char* cls, const char* field )
	{
		__try {
			CSchemaSystemTypeScope* const scope = Interfaces::pSchemaSystem ? Interfaces::pSchemaSystem->FindTypeScopeForModule( module ) : nullptr;
			if ( !scope || !scope->pDeclaredClasses )
				return 0;
			for ( int i = 0; i < scope->uNumDeclaredClasses; ++i ) {
				const CSchemaDeclaredClass* const declared = scope->pDeclaredClasses[ i ].pDeclaredClass;
				const CSchemaClassBinding* const binding   = declared ? declared->pClass : nullptr;
				if ( !binding || !binding->szName || std::strcmp( binding->szName, cls ) != 0 )
					continue;
				for ( int f = 0; f < binding->uNumFields; ++f )
					if ( binding->pFields[ f ].szName && !std::strcmp( binding->pFields[ f ].szName, field ) )
						return binding->pFields[ f ].uOffset;
				return 0;
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return 0;
	}

	struct swap_offsets_t {
		bool m_tried = false;
		std::uint32_t m_renderers = 0, m_sprite_scale = 0, m_light_scale = 0, m_literal = 0, m_type = 0;
		bool ok( ) const { return m_renderers && m_sprite_scale && m_light_scale && m_literal; }
	};
	swap_offsets_t g_offsets{ };

	const swap_offsets_t& swap_offsets( )
	{
		if ( g_offsets.m_tried )
			return g_offsets;
		g_offsets.m_tried        = true;
		g_offsets.m_renderers    = seh_schema_field( "particles.dll", "CParticleSystemDefinition", "m_Renderers" );
		g_offsets.m_sprite_scale = seh_schema_field( "particles.dll", "CBaseRendererSource2", "m_vecColorScale" );
		g_offsets.m_light_scale  = seh_schema_field( "particles.dll", "C_OP_RenderStandardLight", "m_vecColorScale" );
		const char* vec_module   = "particles.dll";
		g_offsets.m_literal      = seh_schema_field( vec_module, "CParticleVecInput", "m_vLiteralValue" );
		if ( !g_offsets.m_literal ) {
			vec_module          = "animationsystem.dll";
			g_offsets.m_literal = seh_schema_field( vec_module, "CParticleVecInput", "m_vLiteralValue" );
		}
		const std::uint32_t type = seh_schema_field( vec_module, "CParticleVecInput", "m_nType" );
		g_offsets.m_type         = type ? type : g_offsets.m_literal - 4; /* amphs: m_nType right before the literal */
		MESSAGE_INFO( "[vp_grenadefx] particle offsets renderers %#x sprite %#x light %#x literal %#x type %#x -> %s", g_offsets.m_renderers,
		              g_offsets.m_sprite_scale, g_offsets.m_light_scale, g_offsets.m_literal, g_offsets.m_type, g_offsets.ok( ) ? "ok" : "MISSING, explosion color off" );
		return g_offsets;
	}

	/* ---- stock vpcf binding data -> tintable copy data ( he explosion: created by the server message by resource id ) ---- */

	constexpr int k_max_renderers = 64;
	constexpr auto k_root_retry   = std::chrono::milliseconds( 500 );
	constexpr auto k_load_timeout = std::chrono::seconds( 20 );

	class particle_swap_t
	{
	public:
		struct slot_t {
			std::uint16_t m_system;
			std::uint16_t m_renderer;
			bool m_light;
			float m_base;
		};
		static constexpr std::size_t k_max_roots = 8, k_max_systems = 64;

		particle_swap_t( const char* tag, std::span< const char* const > roots, std::span< const char* const > copies, std::span< const slot_t > slots )
			: m_tag( tag ), m_roots( roots ), m_copies( copies ), m_slots( slots )
		{
		}

		void update( bool enabled, const c_color& color, float brightness, float max_brightness );
		void release( );

	private:
		bool resolve( );
		void write_tint( const c_color& color, float brightness );
		void restore( );
		void drop_refs( );
		std::uintptr_t literal_of( const slot_t& s, const module_t& particles ) const;

		const char* m_tag;
		std::span< const char* const > m_roots;
		std::span< const char* const > m_copies;
		std::span< const slot_t > m_slots;

		std::uintptr_t m_stock_binding[ k_max_roots ]{ };
		std::uintptr_t m_stock_data[ k_max_roots ]{ };
		std::uintptr_t m_copy_binding[ k_max_systems ]{ };
		std::uint32_t m_tint_key = ~0u;
		steady::time_point m_wait_since{ };
		bool m_requested = false, m_waiting = false, m_resolved = false, m_faulted = false;
	};

	std::uintptr_t particle_swap_t::literal_of( const slot_t& s, const module_t& particles ) const
	{
		const swap_offsets_t& o        = swap_offsets( );
		const std::uint32_t field      = s.m_light ? o.m_light_scale : o.m_sprite_scale;
		const std::uintptr_t definition = field ? rd< std::uintptr_t >( m_copy_binding[ s.m_system ] ) : 0;
		if ( !definition )
			return 0;
		const int count             = rd< int >( definition + o.m_renderers, -1 );
		const std::uintptr_t items  = rd< std::uintptr_t >( definition + o.m_renderers + 8 );
		if ( count <= s.m_renderer || count > k_max_renderers || !items )
			return 0;
		const std::uintptr_t renderer = rd< std::uintptr_t >( items + s.m_renderer * sizeof( std::uintptr_t ) );
		if ( !renderer || !particles.has( rd< std::uintptr_t >( renderer ) ) )
			return 0;
		return renderer + field + o.m_literal;
	}

	bool particle_swap_t::resolve( )
	{
		bool fault = false;
		for ( std::size_t i = 0; i < m_copies.size( ); ++i ) {
			if ( !m_copy_binding[ i ] ) {
				/* strong ref right away: a copy with ref count 0 is purged by the resource gc in ~30 s while the stock binding points at it */
				const std::uintptr_t binding = loaded_binding( m_copies[ i ], fault );
				if ( binding && binding_add_ref( binding ) )
					m_copy_binding[ i ] = binding;
			}
			if ( fault ) {
				MESSAGE_ERROR( "[vp_grenadefx] %s resource query fault, %s color off", m_tag, m_tag );
				m_faulted = true;
				return false;
			}
			if ( !m_copy_binding[ i ] )
				return false;
		}

		const swap_offsets_t& o = swap_offsets( );
		if ( !o.ok( ) ) {
			m_faulted = true;
			return false;
		}

		const module_t particles = module_range( "particles.dll" );
		std::size_t live         = 0;
		for ( const slot_t& s : m_slots ) {
			const std::uintptr_t literal = literal_of( s, particles );
			const int type               = literal ? rd< std::int32_t >( literal - o.m_literal + o.m_type, -1 ) : -1;
			float value[ 3 ]{ -1.f, -1.f, -1.f };
			for ( int c = 0; literal && c < 3; ++c )
				value[ c ] = rd< float >( literal + c * sizeof( float ), -1.f );
			const bool matches = type == 0 && std::fabs( value[ 0 ] - s.m_base ) < 1e-3f && std::fabs( value[ 1 ] - s.m_base ) < 1e-3f &&
			                     std::fabs( value[ 2 ] - s.m_base ) < 1e-3f;
			if ( !matches ) {
				MESSAGE_ERROR( "[vp_grenadefx] %s layout mismatch %s renderer %u light %d literal %p type %d value ( %.3f %.3f %.3f ) base %.3f, %s color off", m_tag,
				               m_copies[ s.m_system ], s.m_renderer, s.m_light ? 1 : 0, reinterpret_cast< void* >( literal ), type, value[ 0 ], value[ 1 ], value[ 2 ],
				               s.m_base, m_tag );
				m_faulted = true;
				return false;
			}
			++live;
		}

		MESSAGE_INFO( "[vp_grenadefx] %s copies ready, systems %zu tint slots %zu / %zu", m_tag, m_copies.size( ), live, m_slots.size( ) );
		m_resolved = true;
		return true;
	}

	void particle_swap_t::write_tint( const c_color& color, const float brightness )
	{
		const std::uint32_t b   = static_cast< std::uint32_t >( std::lround( brightness * 20.f ) ) & 255u;
		const std::uint32_t key = static_cast< std::uint32_t >( color[ 0 ] ) | ( static_cast< std::uint32_t >( color[ 1 ] ) << 8 ) |
		                          ( static_cast< std::uint32_t >( color[ 2 ] ) << 16 ) | ( b << 24 );
		if ( key == m_tint_key )
			return;
		m_tint_key = key;

		const module_t particles = module_range( "particles.dll" );
		const float tint[ 3 ]{ color[ 0 ] / 255.f * brightness, color[ 1 ] / 255.f * brightness, color[ 2 ] / 255.f * brightness };
		for ( const slot_t& s : m_slots ) {
			const std::uintptr_t literal = literal_of( s, particles );
			for ( int i = 0; literal && i < 3; ++i )
				wr( literal + i * sizeof( float ), s.m_base * tint[ i ] );
		}
	}

	void particle_swap_t::drop_refs( )
	{
		for ( std::uintptr_t& binding : m_copy_binding )
			if ( binding ) {
				binding_release_ref( binding );
				binding = 0;
			}
	}

	void particle_swap_t::restore( )
	{
		for ( std::size_t i = 0; i < m_roots.size( ); ++i ) {
			const std::uintptr_t stock = m_stock_binding[ i ];
			if ( stock && m_stock_data[ i ] && rd< std::uintptr_t >( stock ) != m_stock_data[ i ] )
				wr( stock, m_stock_data[ i ] );
			m_stock_binding[ i ] = 0;
			m_stock_data[ i ]    = 0;
		}
	}

	void particle_swap_t::update( const bool enabled, const c_color& color, const float brightness, const float max_brightness )
	{
		if ( !enabled || m_faulted ) {
			restore( );
			return;
		}
		if ( !n_world::local_pawn( ) )
			return;

		const steady::time_point now = steady::now( );
		if ( !m_requested ) {
			m_requested  = true;
			m_wait_since = now;
			if ( !res( ).ok( ) || !write_entries( "explosion", n_vp_grenadefx_he::k_entries, g_he_files ) ) {
				MESSAGE_ERROR( "[vp_grenadefx] %s resource loader / files unavailable, %s color off", m_tag, m_tag );
				m_faulted = true;
				return;
			}
			for ( const char* path : m_copies )
				if ( !request_load( path ) ) {
					MESSAGE_ERROR( "[vp_grenadefx] %s resource load fault %s", m_tag, path );
					m_faulted = true;
					return;
				}
		}

		if ( !m_resolved && !resolve( ) ) {
			if ( !m_faulted && now - m_wait_since > k_load_timeout ) {
				MESSAGE_ERROR( "[vp_grenadefx] %s copies never finished loading, %s color off", m_tag, m_tag );
				m_faulted = true;
			}
			return;
		}

		/* safety net: a copy's data gone = stock back before the next effect */
		for ( std::size_t i = 0; i < m_roots.size( ); ++i )
			if ( m_stock_binding[ i ] && !rd< std::uintptr_t >( m_copy_binding[ i ] ) ) {
				MESSAGE_ERROR( "[vp_grenadefx] %s copy data vanished ( root %s ), %s color off", m_tag, m_roots[ i ], m_tag );
				restore( );
				m_faulted = true;
				return;
			}

		write_tint( color, std::isfinite( brightness ) ? std::clamp( brightness, 0.1f, max_brightness ) : 1.f );

		/* stock root: the map precaches it, may come later; retried every 500 ms */
		if ( m_waiting && now - m_wait_since < k_root_retry )
			return;
		m_waiting = false;
		bool all  = true;
		for ( std::size_t i = 0; i < m_roots.size( ); ++i ) {
			if ( m_stock_binding[ i ] )
				continue;
			bool fault                      = false;
			const std::uintptr_t stock      = loaded_binding( m_roots[ i ], fault );
			const std::uintptr_t copy_data  = rd< std::uintptr_t >( m_copy_binding[ i ] );
			const std::uintptr_t stock_data = stock ? rd< std::uintptr_t >( stock ) : 0;
			if ( fault || !stock_data || !copy_data || stock_data == copy_data ) {
				all = false;
				continue;
			}
			if ( !wr( stock, copy_data ) ) {
				MESSAGE_ERROR( "[vp_grenadefx] %s binding write failed ( root %s )", m_tag, m_roots[ i ] );
				restore( );
				m_faulted = true;
				return;
			}
			m_stock_binding[ i ] = stock;
			m_stock_data[ i ]    = stock_data;
			MESSAGE_INFO( "[vp_grenadefx] %s root swapped %s data %p -> %p", m_tag, m_roots[ i ], reinterpret_cast< void* >( stock_data ),
			              reinterpret_cast< void* >( copy_data ) );
		}
		if ( !all ) {
			m_waiting    = true;
			m_wait_since = now;
		}
	}

	void particle_swap_t::release( )
	{
		restore( );
		drop_refs( );
		m_tint_key = ~0u;
		m_requested = m_waiting = m_resolved = m_faulted = false;
	}

	template< class E, std::size_t N >
	constexpr std::array< const char*, N > entry_paths( const E ( &entries )[ N ] )
	{
		std::array< const char*, N > out{ };
		for ( std::size_t i = 0; i < N; ++i )
			out[ i ] = entries[ i ].path;
		return out;
	}

	namespace he = n_vp_grenadefx_he;
	constexpr auto k_he_copies = entry_paths( he::k_entries );
	constexpr auto k_he_slots  = [ ] {
		std::array< particle_swap_t::slot_t, std::size( he::k_tint_slots ) > out{ };
		for ( std::size_t i = 0; i < out.size( ); ++i )
			out[ i ] = { he::k_tint_slots[ i ].system, he::k_tint_slots[ i ].renderer, he::k_tint_slots[ i ].light, he::k_tint_slots[ i ].base };
		return out;
	}( );
	static_assert( std::size( he::k_stock_roots ) <= particle_swap_t::k_max_roots && std::size( he::k_entries ) <= particle_swap_t::k_max_systems );

	particle_swap_t g_explosion{ "explosion", he::k_stock_roots, k_he_copies, k_he_slots };

	/* ---- molotov: C_Inferno effect name getter -> tintable copy, colour on cp 16 every frame ---- */

	constexpr std::uintptr_t k_inferno_effect     = 0x10C8;
	constexpr std::uintptr_t k_effect_collection  = 0x20;
	constexpr std::size_t k_set_control_point     = 17;
	constexpr int k_fire_tint_cp                  = 16;
	constexpr std::size_t k_first_slot = 64, k_last_slot = 512, k_getter_scan = 0x30;

	constexpr const char* k_stock_molotov    = "particles/inferno_fx/molotov_groundfire.vpcf";
	constexpr const char* k_stock_incendiary = "particles/inferno_fx/incendiary_groundfire.vpcf";
	constexpr const char* k_tint_molotov     = "particles/embedded/inferno_tint_molotov_groundfire_v1.vpcf";
	constexpr const char* k_tint_incendiary  = "particles/embedded/inferno_tint_incendiary_groundfire_v1.vpcf";

	using effect_name_fn = const char*( __fastcall* )( std::uintptr_t );
	effect_name_fn g_name_original = nullptr;
	std::uintptr_t g_name_slot     = 0;
	const char* g_molotov_name     = nullptr;
	const char* g_incendiary_name  = nullptr;
	/* returned to the client: leaked heap copies, a pointer it keeps stays valid after unload */
	const char* g_tint_molotov_name    = nullptr;
	const char* g_tint_incendiary_name = nullptr;
	std::atomic< bool > g_swap_ready{ false };

	struct fire_t {
		bool m_install_tried = false, m_installed = false, m_loaded = false, m_faulted = false, m_logged_effect = false;
		module_t m_particles{ };
	};
	fire_t g_fire{ };

	const char* __fastcall hk_effect_name( const std::uintptr_t inferno )
	{
		const char* const name = g_name_original ? g_name_original( inferno ) : nullptr;
		if ( !g_swap_ready.load( std::memory_order_relaxed ) || !name )
			return name;
		if ( name == g_molotov_name )
			return g_tint_molotov_name;
		if ( name == g_incendiary_name )
			return g_tint_incendiary_name;
		return name;
	}

	bool fire_install( )
	{
		g_fire.m_install_tried = true;
		const module_t client  = module_range( "client.dll" );
		g_fire.m_particles     = module_range( "particles.dll" );
		if ( !client.m_base || !g_fire.m_particles.m_base ) {
			MESSAGE_ERROR( "[vp_grenadefx] modules missing client %p particles %p", reinterpret_cast< void* >( client.m_base ),
			               reinterpret_cast< void* >( g_fire.m_particles.m_base ) );
			return false;
		}
		const std::uintptr_t vtable = n_vp_grenadefx::rtti_vtable( "client.dll", "C_Inferno" );
		if ( !vtable ) {
			MESSAGE_ERROR( "[vp_grenadefx] C_Inferno vtable not found, molotov color off" );
			return false;
		}

		for ( std::size_t slot = k_first_slot; slot < k_last_slot; ++slot ) {
			const std::uintptr_t entry = rd< std::uintptr_t >( vtable + slot * sizeof( std::uintptr_t ) );
			if ( !client.has( entry ) )
				break;

			std::uint8_t code[ k_getter_scan + 7 ]{ };
			for ( std::size_t i = 0; i < sizeof( code ); ++i )
				code[ i ] = rd< std::uint8_t >( entry + i, 0xCC );

			const char* molotov    = nullptr;
			const char* incendiary = nullptr;
			for ( std::size_t i = 0; i < k_getter_scan; ++i ) {
				/* lea r64, [ rip + disp32 ] */
				if ( ( code[ i ] != 0x48 && code[ i ] != 0x4C ) || code[ i + 1 ] != 0x8D || ( code[ i + 2 ] & 0xC7 ) != 0x05 )
					continue;
				std::int32_t disp = 0;
				std::memcpy( &disp, &code[ i + 3 ], sizeof( disp ) );
				const std::uintptr_t target = entry + i + 7 + static_cast< std::intptr_t >( disp );
				if ( !client.has( target ) )
					continue;
				if ( string_equals( target, k_stock_molotov ) )
					molotov = reinterpret_cast< const char* >( target );
				else if ( string_equals( target, k_stock_incendiary ) )
					incendiary = reinterpret_cast< const char* >( target );
			}
			if ( !molotov )
				continue;

			const auto leak = [ ]( const char* text ) {
				const std::size_t size = std::strlen( text ) + 1;
				char* const copy       = static_cast< char* >( HeapAlloc( GetProcessHeap( ), 0, size ) );
				if ( copy )
					std::memcpy( copy, text, size );
				return static_cast< const char* >( copy );
			};
			g_tint_molotov_name    = leak( k_tint_molotov );
			g_tint_incendiary_name = leak( k_tint_incendiary );
			if ( !g_tint_molotov_name || !g_tint_incendiary_name ) {
				MESSAGE_ERROR( "[vp_grenadefx] molotov name copy alloc failed" );
				return false;
			}
			g_molotov_name    = molotov;
			g_incendiary_name = incendiary;
			g_name_slot       = vtable + slot * sizeof( std::uintptr_t );
			g_name_original   = reinterpret_cast< effect_name_fn >( entry );
			if ( !write_slot( g_name_slot, reinterpret_cast< std::uintptr_t >( &hk_effect_name ) ) ) {
				MESSAGE_ERROR( "[vp_grenadefx] vtable write failed slot %zu", slot );
				g_name_slot     = 0;
				g_name_original = nullptr;
				return false;
			}
			MESSAGE_INFO( "[vp_grenadefx] molotov name slot %zu incendiary %s", slot, incendiary ? "yes" : "no" );
			return true;
		}
		MESSAGE_ERROR( "[vp_grenadefx] molotov name getter not found in C_Inferno vtable" );
		return false;
	}

	bool fire_load( )
	{
		if ( !res( ).ok( ) || !write_entries( "molotov", n_vp_grenadefx_inferno::k_entries, g_inferno_files ) ) {
			MESSAGE_ERROR( "[vp_grenadefx] resource loader / files unavailable, molotov color off" );
			return false;
		}
		for ( const char* path : { k_tint_molotov, k_tint_incendiary } )
			if ( !request_load( path ) ) {
				MESSAGE_ERROR( "[vp_grenadefx] resource load fault %s", path );
				return false;
			}
		MESSAGE_INFO( "[vp_grenadefx] molotov resources requested" );
		return true;
	}

	bool seh_set_control_point( const std::uintptr_t function, const std::uintptr_t collection, const int cp, const Vector3D* value )
	{
		__try {
			reinterpret_cast< void( __fastcall* )( std::uintptr_t, int, const Vector3D* ) >( function )( collection, cp, value );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void fire_push_tint( )
	{
		const c_color c         = GET_VARIABLE( g_variables.m_custom_molotov_color, c_color );
		const float raw         = GET_VARIABLE( g_variables.m_vp_grenadefx_molotov_brightness, float );
		const float brightness  = std::isfinite( raw ) ? std::clamp( raw, 0.2f, 4.f ) : 1.6f;
		const Vector3D tint( c[ 0 ] / 255.f * brightness, c[ 1 ] / 255.f * brightness, c[ 2 ] / 255.f * brightness );

		for ( int index = EntitySystem::NextEntityIndex( 64 ); index >= 0; index = EntitySystem::NextEntityIndex( index ) ) {
			C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( index );
			const char* const name     = entity ? n_materials::class_name( entity ) : nullptr;
			if ( !name || std::strcmp( name, "C_Inferno" ) != 0 )
				continue;

			const std::uintptr_t effect     = rd< std::uintptr_t >( reinterpret_cast< std::uintptr_t >( entity ) + k_inferno_effect );
			const std::uintptr_t collection = effect ? rd< std::uintptr_t >( effect + k_effect_collection ) : 0;
			const std::uintptr_t vtable     = collection ? rd< std::uintptr_t >( collection ) : 0;
			const std::uintptr_t function   = vtable ? rd< std::uintptr_t >( vtable + k_set_control_point * sizeof( std::uintptr_t ) ) : 0;
			if ( !effect )
				continue;
			if ( !g_fire.m_particles.has( vtable ) || !g_fire.m_particles.has( function ) ) {
				if ( !g_fire.m_logged_effect ) {
					g_fire.m_logged_effect = true;
					MESSAGE_ERROR( "[vp_grenadefx] inferno effect layout mismatch effect %p collection %p vtable %p", reinterpret_cast< void* >( effect ),
					               reinterpret_cast< void* >( collection ), reinterpret_cast< void* >( vtable ) );
				}
				continue;
			}
			if ( !seh_set_control_point( function, collection, k_fire_tint_cp, &tint ) ) {
				MESSAGE_ERROR( "[vp_grenadefx] set control point fault, molotov color suspended" );
				g_fire.m_faulted = true;
				g_swap_ready     = false;
				return;
			}
		}
	}

	void fire_frame( )
	{
		if ( !GET_VARIABLE( g_variables.m_custom_molotov, bool ) || g_fire.m_faulted ) {
			g_swap_ready = false;
			return;
		}
		if ( !g_fire.m_install_tried )
			g_fire.m_installed = fire_install( );
		if ( !g_fire.m_installed || !n_world::local_pawn( ) || !EntitySystem::pEntitySystem ) {
			g_swap_ready = false;
			return;
		}
		if ( !g_fire.m_loaded ) {
			g_fire.m_loaded = fire_load( );
			if ( !g_fire.m_loaded ) {
				g_fire.m_faulted = true;
				return;
			}
		}
		g_swap_ready = true;
		fire_push_tint( );
	}

	/* ---- smoke: materials/dev/smoke_volume.vmat handle -> compiled copy with g_vSmokeColor ( cache per colour ) ---- */

	/* stock smoke_volume.vmat params ( amphs Source2Viewer dump 2026-10-07 ), only g_vSmokeColor changes */
	constexpr char k_smoke_vmat_head[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "smoke_volume.vfx"
	g_bExtraSample = 1
	g_nShadowInterpolateRaySteps = 4
	g_nShadowQuality = 4
	g_flAmbientStrength = 0.6
	g_flAOEffectDistance = 16.0
	g_flAOEffectStrength = 0.06
	g_flBoilStrength = -0.3
	g_flCSMDepthBiasX10 = -0.012
	g_flDensity = 0.85
	g_flDirectStrength = 0.35
	g_flInteriorDarkening = 0.5
	g_flNoiseMax = 1.05
	g_flNoiseMin = 0.0
	g_flNoiseNormalStrength = 0.5
	g_flNoiseNormalStrengthDirect = 0.5
	g_flNoiseOffset = -0.95
	g_flNoisePower = 1.0
	g_flNoiseScaleHigh = 7.0
	g_flNoiseScaleLow = 3.0
	g_flNoiseSpeed = 1.5
	g_flNoiseStrengthHigh = 0.35
	g_flNoiseStrengthLow = 0.5
	g_flRayStepLength = 6.0
	g_flRimLightStrength = 0.25
	g_flSmokeNoiseStrength = 0.8
	g_flVolumeNormalBlend = 0.5
	g_flWispy = 0.0
	g_tSmokeNoiseTex = resource:"materials/dev/noise/worley_perlin_z0000_tga_37c9ebc1.vtex"
)#";
	constexpr const char* k_smoke_material         = "materials/dev/smoke_volume.vmat";
	constexpr std::uintptr_t k_precache_handle_off = 0x10;

	struct smoke_t {
		std::uintptr_t m_slot = 0, m_original = 0;
		std::unordered_map< std::uint32_t, std::uintptr_t > m_variants{ };
		std::uint32_t m_pending_key = ~0u;
		steady::time_point m_pending_since{ };
		unsigned m_generation = 0;
		bool m_lookup_tried = false, m_swapped = false, m_faulted = false;
	};
	smoke_t g_smoke{ };

	/* client static precache list { const char* name; ?; CStrongHandle* handle }: address of the handle */
	std::uintptr_t find_precache_handle_slot( const char* path )
	{
		const auto client = reinterpret_cast< std::uintptr_t >( GetModuleHandleA( "client.dll" ) );
		if ( !client )
			return 0;
		const std::size_t length = std::strlen( path ) + 1;

		std::uintptr_t string_va = 0;
		for_each_section( client, [ & ]( const IMAGE_SECTION_HEADER& s ) {
			if ( ( s.Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA ) && !( s.Characteristics & IMAGE_SCN_MEM_WRITE ) )
				string_va = seh_scan_bytes( client + s.VirtualAddress, client + s.VirtualAddress + s.Misc.VirtualSize, path, length, true );
			return string_va != 0;
		} );
		if ( !string_va )
			return 0;

		std::uintptr_t found = 0;
		for_each_section( client, [ & ]( const IMAGE_SECTION_HEADER& s ) {
			if ( !( s.Characteristics & IMAGE_SCN_MEM_WRITE ) )
				return false;
			const std::uintptr_t begin = client + s.VirtualAddress, end = begin + s.Misc.VirtualSize;
			const std::uintptr_t entry = seh_scan_qword( begin, end, string_va );
			const std::uintptr_t slot  = entry ? rd< std::uintptr_t >( entry + k_precache_handle_off ) : 0;
			if ( slot >= begin && slot < end )
				found = slot;
			return found != 0;
		} );
		return found;
	}

	/* alpha = how much of the colour goes over the shader's neutral white */
	bool smoke_value( float* out )
	{
		if ( !GET_VARIABLE( g_variables.m_custom_smoke, bool ) )
			return false;
		const c_color c      = GET_VARIABLE( g_variables.m_custom_smoke_color, c_color );
		const float strength = c[ 3 ] / 255.f;
		for ( int i = 0; i < 3; ++i )
			out[ i ] = 1.f + ( c[ i ] / 255.f - 1.f ) * strength;
		return true;
	}

	void smoke_restore( )
	{
		if ( g_smoke.m_swapped && g_smoke.m_slot && g_smoke.m_original )
			wr( g_smoke.m_slot, g_smoke.m_original );
		g_smoke.m_swapped = false;
	}

	void smoke_frame( )
	{
		float value[ 3 ]{ };
		if ( !smoke_value( value ) || g_smoke.m_faulted ) {
			smoke_restore( );
			return;
		}
		if ( !g_smoke.m_lookup_tried ) {
			g_smoke.m_lookup_tried = true;
			g_smoke.m_slot         = find_precache_handle_slot( k_smoke_material );
			if ( g_smoke.m_slot ) {
				MESSAGE_INFO( "[vp_grenadefx] smoke material handle slot %p", reinterpret_cast< void* >( g_smoke.m_slot ) );
			}
			else {
				MESSAGE_ERROR( "[vp_grenadefx] smoke material handle slot not found, smoke color off" );
			}
		}
		if ( !g_smoke.m_slot )
			return;

		const std::uintptr_t current = rd< std::uintptr_t >( g_smoke.m_slot );
		if ( !current )
			return;
		if ( !g_smoke.m_swapped )
			g_smoke.m_original = current;

		const auto q            = [ ]( const float v ) { return static_cast< std::uint32_t >( std::clamp( std::lround( v * 255.f ), 0l, 255l ) ); };
		const std::uint32_t key = q( value[ 0 ] ) | ( q( value[ 1 ] ) << 8 ) | ( q( value[ 2 ] ) << 16 );

		std::uintptr_t binding = 0;
		if ( const auto it = g_smoke.m_variants.find( key ); it != g_smoke.m_variants.end( ) )
			binding = it->second;
		else {
			/* dragging the picker: compile only once the colour holds still 150 ms */
			const steady::time_point now = steady::now( );
			if ( key != g_smoke.m_pending_key ) {
				g_smoke.m_pending_key   = key;
				g_smoke.m_pending_since = now;
			}
			if ( now - g_smoke.m_pending_since < std::chrono::milliseconds( 150 ) || g_smoke.m_variants.size( ) >= 256 )
				return;

			/* the shader runs SrgbGammaToLinear( g_vSmokeColor ): srgb in */
			const std::string kv = std::format( "{}\tg_vSmokeColor = [{}, {}, {}, 0.0]\n}}\n", k_smoke_vmat_head, ( key & 255 ) / 255.f,
			                                    ( ( key >> 8 ) & 255 ) / 255.f, ( ( key >> 16 ) & 255 ) / 255.f );
			/* generation: created materials die with the map, a name is never handed back after a level change */
			const std::string name = std::format( "materials/dev/botox_smoke_volume_{}_{:06x}.vmat", g_smoke.m_generation, key );
			void** const handle    = n_materials::create_material( name.c_str( ), kv.c_str( ) );
			if ( !handle || !n_materials::handle_material( handle ) ) {
				MESSAGE_ERROR( "[vp_grenadefx] smoke material compile failed key %06x, smoke color off", key );
				g_smoke.m_faulted = true;
				smoke_restore( );
				return;
			}
			binding = reinterpret_cast< std::uintptr_t >( handle );
			g_smoke.m_variants.emplace( key, binding );
			MESSAGE_INFO( "[vp_grenadefx] smoke material compiled key %06x handle %p", key, static_cast< void* >( handle ) );
		}

		if ( current != binding && wr( g_smoke.m_slot, binding ) )
			g_smoke.m_swapped = true;
	}

	/* ---- restore ---- */

	std::atomic< bool > g_restored{ false };

	void restore_all( )
	{
		smoke_restore( );
		g_explosion.release( );
		g_swap_ready = false;
		if ( g_name_slot && g_name_original && write_slot( g_name_slot, reinterpret_cast< std::uintptr_t >( g_name_original ) ) )
			g_name_slot = 0;
	}
}

/* ---- RTTI vtable ( offset 0 locator ), shared with vp_grenadefx_layers.cpp ---- */
std::uintptr_t n_vp_grenadefx::rtti_vtable( const char* module_name, const char* type_name )
{
	const auto base = reinterpret_cast< std::uintptr_t >( GetModuleHandleA( module_name ) );
	if ( !base )
		return 0;
	char mangled[ 256 ];
	std::snprintf( mangled, sizeof( mangled ), ".?AV%s@@", type_name );
	const std::size_t length = std::strlen( mangled ) + 1;

	std::uintptr_t name = 0;
	for_each_section( base, [ & ]( const IMAGE_SECTION_HEADER& s ) {
		if ( !( s.Characteristics & IMAGE_SCN_MEM_EXECUTE ) )
			name = seh_scan_bytes( base + s.VirtualAddress, base + s.VirtualAddress + s.Misc.VirtualSize, mangled, length, false );
		return name != 0;
	} );
	if ( !name )
		return 0;
	const auto td_rva = static_cast< std::uint32_t >( name - 0x10 - base );

	std::uintptr_t col = 0;
	for_each_section( base, [ & ]( const IMAGE_SECTION_HEADER& s ) {
		if ( ( s.Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA ) && !( s.Characteristics & ( IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE ) ) )
			col = seh_scan_col( base, base + s.VirtualAddress, base + s.VirtualAddress + s.Misc.VirtualSize, td_rva );
		return col != 0;
	} );
	if ( !col )
		return 0;

	std::uintptr_t vtable = 0;
	for_each_section( base, [ & ]( const IMAGE_SECTION_HEADER& s ) {
		if ( ( s.Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA ) && !( s.Characteristics & ( IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE ) ) ) {
			const std::uintptr_t meta = seh_scan_qword( base + s.VirtualAddress, base + s.VirtualAddress + s.Misc.VirtualSize, col );
			vtable                    = meta ? meta + 8 : 0;
		}
		return vtable != 0;
	} );
	return vtable;
}

void n_vp_grenadefx::on_frame_stage( const int stage )
{
	if ( g_ctx.m_unloading ) {
		if ( !g_restored.exchange( true ) )
			restore_all( );
		return;
	}
	if ( stage != 7 )
		return;

	smoke_frame( );
	g_explosion.update( GET_VARIABLE( g_variables.m_vp_grenadefx_explosion, bool ), GET_VARIABLE( g_variables.m_vp_grenadefx_explosion_color, c_color ),
	                    GET_VARIABLE( g_variables.m_vp_grenadefx_explosion_brightness, float ), 4.f );
	fire_frame( );
}

void n_vp_grenadefx::on_level_shutdown( )
{
	smoke_restore( );
	g_smoke.m_variants.clear( );
	g_smoke.m_pending_key = ~0u;
	g_smoke.m_faulted     = false;
	++g_smoke.m_generation;
	g_explosion.release( );
	g_swap_ready         = false;
	g_fire.m_loaded      = false;
	g_fire.m_faulted     = false;
	g_fire.m_logged_effect = false;
}

/* f_world::shutdown waits for the game thread restore first; this only runs when that never came */
void n_vp_grenadefx::shutdown( )
{
	if ( !g_restored.exchange( true ) )
		restore_all( );
}

void n_vp_grenadefx::on_draw_flash( )
{
	if ( !GET_VARIABLE( g_variables.m_vp_grenadefx_flash, bool ) || g_ctx.m_unloading || !EntitySystem::pEntitySystem )
		return;
	C_CSPlayerPawn* const pawn  = C_CSPlayerPawn::GetLocalPlayer( );
	void** const services       = n_view::field< void* >( pawn, "C_BasePlayerPawn", "m_pObserverServices" );
	const std::uint32_t* handle = services && *services ? n_view::field< std::uint32_t >( *services, "CPlayer_ObserverServices", "m_hObserverTarget" ) : nullptr;
	C_BaseEntity* const target  = handle ? n_hud::from_handle( *handle ) : nullptr;
	void* const view            = target ? static_cast< void* >( target ) : static_cast< void* >( pawn );
	const float* const overlay  = n_view::field< float >( view, "C_CSPlayerPawnBase", "m_flFlashOverlayAlpha" );
	const float* const shot     = n_view::field< float >( view, "C_CSPlayerPawnBase", "m_flFlashScreenshotAlpha" );
	if ( overlay && shot )
		flash_color::set_alphas( *overlay, *shot );
}
