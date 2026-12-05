#include "materials.h"
#include "../../config/variables.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <vector>

namespace
{
	enum e_chams_kind : int {
		chams_kind_none = 0,
		chams_kind_player,
		chams_kind_arms,
		chams_kind_sleeve,
		chams_kind_weapon,
	};

	enum e_chams_mat_style : int {
		mat_style_flat = 0,
		mat_style_shaded,
		mat_style_wireframe,
		mat_style_glow,
		mat_style_max
	};

	struct chams_layer_cfg_t {
		std::atomic< int > m_style{ -1 }; // -1 = unused, 0 = original, >=1 = custom style
		std::atomic< std::uint32_t > m_rgba{ 0xFFFFFFFFu };
	};

	struct chams_group_cfg_t {
		chams_layer_cfg_t m_layers[ chams_max_layers ]{ };
	};

	struct chams_shared_t {
		std::atomic< bool > m_enemy_enable{ false };
		std::atomic< bool > m_local_enable{ false };
		chams_group_cfg_t m_enemy_vis;
		chams_group_cfg_t m_enemy_invis;
		chams_group_cfg_t m_arms;
		chams_group_cfg_t m_sleeve;
		chams_group_cfg_t m_weapon;

		std::atomic< void* > m_mat_vis[ mat_style_max ]{ };
		std::atomic< void* > m_mat_invis[ mat_style_max ]{ };
	};

	chams_shared_t g_chams{ };
	bool g_mats_created = false;

	constexpr char k_flat_vis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_unlitgeneric.vfx"
	F_RENDER_BACKFACES = 0
	F_DISABLE_Z_BUFFERING = 0
	F_PAINT_VERTEX_COLORS = 1
	F_TRANSLUCENT = 1
	F_BLEND_MODE = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

	constexpr char k_flat_invis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_unlitgeneric.vfx"
	F_RENDER_BACKFACES = 0
	F_DISABLE_Z_BUFFERING = 1
	F_PAINT_VERTEX_COLORS = 1
	F_TRANSLUCENT = 1
	F_BLEND_MODE = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

	constexpr char k_shaded_vis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_complex.vfx"
	F_DISABLE_Z_BUFFERING = 0
	F_PAINT_VERTEX_COLORS = 1
	F_TRANSLUCENT = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

	constexpr char k_shaded_invis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_complex.vfx"
	F_DISABLE_Z_BUFFERING = 1
	F_PAINT_VERTEX_COLORS = 1
	F_TRANSLUCENT = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

	constexpr char k_wire_vis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_unlitgeneric.vfx"
	F_WIREFRAME = 1
	F_DISABLE_Z_BUFFERING = 0
	F_PAINT_VERTEX_COLORS = 1
	F_TRANSLUCENT = 1
	F_BLEND_MODE = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

	constexpr char k_wire_invis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_unlitgeneric.vfx"
	F_WIREFRAME = 1
	F_DISABLE_Z_BUFFERING = 1
	F_PAINT_VERTEX_COLORS = 1
	F_TRANSLUCENT = 1
	F_BLEND_MODE = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
	g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
})";

	constexpr char k_glow_vis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_DISABLE_Z_BUFFERING = 0
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 2.0
	g_flFresnelFalloff = 1.0
	g_flFresnelMax = 1.0
	g_flFresnelMin = 0.05
})";

	constexpr char k_glow_invis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_effects.vfx"
	F_ADDITIVE_BLEND = 1
	F_BLEND_MODE = 1
	F_TRANSLUCENT = 1
	F_DISABLE_Z_BUFFERING = 1
	g_vColorTint = [1.0, 1.0, 1.0, 1.0]
	g_flFresnelExponent = 2.0
	g_flFresnelFalloff = 1.0
	g_flFresnelMax = 1.0
	g_flFresnelMin = 0.05
})";

	int map_menu_material( const int id )
	{
		if ( id <= 0 )
			return id; // -1 = none, 0 = original
		switch ( id ) {
		case 1: return 1 + mat_style_flat;
		case 3: return 1 + mat_style_wireframe;
		case 4:
		case 14:
		case 18: return 1 + mat_style_glow;
		default: return 1 + mat_style_shaded;
		}
	}

	void sync_group( chams_group_cfg_t& dst, const std::vector< int >& layers, const std::vector< c_color >& colors )
	{
		const int n = static_cast< int >( ( std::min )( { static_cast< std::size_t >( chams_max_layers ), layers.size( ), colors.size( ) } ) );
		for ( int i = 0; i < chams_max_layers; ++i ) {
			if ( i < n && layers[ i ] >= 0 ) {
				dst.m_layers[ i ].m_style.store( map_menu_material( layers[ i ] ), std::memory_order_relaxed );
				const c_color& c = colors[ i ];
				const std::uint32_t rgba = static_cast< std::uint32_t >( c[ 0 ] ) | ( static_cast< std::uint32_t >( c[ 1 ] ) << 8 ) |
				                           ( static_cast< std::uint32_t >( c[ 2 ] ) << 16 ) | ( static_cast< std::uint32_t >( c[ 3 ] ) << 24 );
				dst.m_layers[ i ].m_rgba.store( rgba, std::memory_order_relaxed );
			} else {
				dst.m_layers[ i ].m_style.store( -1, std::memory_order_relaxed );
			}
		}
	}

	int classify_chams_material( void* material )
	{
		const char* name = n_materials::material_name( material );
		if ( !name )
			return chams_kind_none;

		if ( std::strstr( name, "characters/models/" ) ) {
			if ( std::strstr( name, "sleeve" ) )
				return chams_kind_sleeve;
			if ( std::strstr( name, "arms" ) || std::strstr( name, "glove" ) )
				return chams_kind_arms;
			return chams_kind_player;
		}
		if ( std::strstr( name, "v_glove" ) || std::strstr( name, "sleeve" ) )
			return std::strstr( name, "sleeve" ) ? chams_kind_sleeve : chams_kind_arms;
		if ( std::strstr( name, "weapons/models/" ) )
			return chams_kind_weapon;
		return chams_kind_none;
	}

	bool has_active_layers( const chams_group_cfg_t& grp )
	{
		for ( int i = 0; i < chams_max_layers; ++i ) {
			if ( grp.m_layers[ i ].m_style.load( std::memory_order_relaxed ) >= 0 )
				return true;
		}
		return false;
	}
}

void n_materials::chams_frame( const bool restore )
{
	if ( restore ) {
		g_chams.m_enemy_enable.store( false, std::memory_order_relaxed );
		g_chams.m_local_enable.store( false, std::memory_order_relaxed );
		return;
	}

	if ( !g_mats_created ) {
		static void** h_vis[ mat_style_max ] = {
			create_material( "materials/botox/chams_flat_vis.vmat", k_flat_vis ),
			create_material( "materials/botox/chams_shaded_vis.vmat", k_shaded_vis ),
			create_material( "materials/botox/chams_wire_vis.vmat", k_wire_vis ),
			create_material( "materials/botox/chams_glow_vis.vmat", k_glow_vis ),
		};
		static void** h_invis[ mat_style_max ] = {
			create_material( "materials/botox/chams_flat_invis.vmat", k_flat_invis ),
			create_material( "materials/botox/chams_shaded_invis.vmat", k_shaded_invis ),
			create_material( "materials/botox/chams_wire_invis.vmat", k_wire_invis ),
			create_material( "materials/botox/chams_glow_invis.vmat", k_glow_invis ),
		};
		for ( int i = 0; i < mat_style_max; ++i ) {
			g_chams.m_mat_vis[ i ].store( handle_material( h_vis[ i ] ), std::memory_order_relaxed );
			g_chams.m_mat_invis[ i ].store( handle_material( h_invis[ i ] ), std::memory_order_relaxed );
		}
		g_mats_created = true;
	}

	g_chams.m_enemy_enable.store( GET_VARIABLE( g_variables.m_chams_enable, bool ), std::memory_order_relaxed );
	g_chams.m_local_enable.store( GET_VARIABLE( g_variables.m_chams_local_enable, bool ), std::memory_order_relaxed );

	sync_group( g_chams.m_enemy_vis, GET_VARIABLE( g_variables.m_chams_visible_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_visible_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_enemy_invis, GET_VARIABLE( g_variables.m_chams_occluded_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_occluded_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_arms, GET_VARIABLE( g_variables.m_chams_arms_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_arms_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_sleeve, GET_VARIABLE( g_variables.m_chams_sleeve_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_sleeve_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_weapon, GET_VARIABLE( g_variables.m_chams_weapon_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_weapon_colors, std::vector< c_color > ) );
}

bool n_materials::chams_draw( fn_draw_array_t original, void* a1, void* a2, void* data, const int count, void* a5, void* a6, void* a7, void* a8,
                              void*& result )
{
	const bool enemy_on = g_chams.m_enemy_enable.load( std::memory_order_relaxed );
	const bool local_on = g_chams.m_local_enable.load( std::memory_order_relaxed );
	if ( ( !enemy_on && !local_on ) || !data || count <= 0 || count > 4096 )
		return false;

	auto* prims = static_cast< draw_primitive_t* >( data );
	int batch_kind = chams_kind_none;
	for ( int i = 0; i < count; ++i ) {
		const int k = classify_chams_material( prims[ i ].m_material );
		if ( k != chams_kind_none ) {
			batch_kind = k;
			break;
		}
	}
	if ( batch_kind == chams_kind_none )
		return false;

	const chams_group_cfg_t* vis_grp   = nullptr;
	const chams_group_cfg_t* invis_grp = nullptr;
	if ( batch_kind == chams_kind_player ) {
		if ( !enemy_on )
			return false;
		vis_grp   = &g_chams.m_enemy_vis;
		invis_grp = &g_chams.m_enemy_invis;
	} else {
		if ( !local_on )
			return false;
		if ( batch_kind == chams_kind_arms )
			vis_grp = &g_chams.m_arms;
		else if ( batch_kind == chams_kind_sleeve )
			vis_grp = &g_chams.m_sleeve;
		else if ( batch_kind == chams_kind_weapon )
			vis_grp = &g_chams.m_weapon;
	}

	const bool has_vis   = vis_grp && has_active_layers( *vis_grp );
	const bool has_invis = invis_grp && has_active_layers( *invis_grp );
	if ( !has_vis && !has_invis )
		return false;

	struct saved_prim_t {
		void* m_mat;
		void* m_mat2;
		std::uint8_t m_rgba[ 4 ];
		bool m_match;
	};
	std::vector< saved_prim_t > saved( static_cast< std::size_t >( count ) );
	for ( int i = 0; i < count; ++i ) {
		saved[ i ].m_mat   = prims[ i ].m_material;
		saved[ i ].m_mat2  = prims[ i ].m_material2;
		std::memcpy( saved[ i ].m_rgba, prims[ i ].m_rgba, 4 );
		saved[ i ].m_match = classify_chams_material( prims[ i ].m_material ) == batch_kind;
	}

	auto run_pass = [ & ]( const chams_group_cfg_t& grp, const bool occluded ) {
		for ( int l = 0; l < chams_max_layers; ++l ) {
			const int style = grp.m_layers[ l ].m_style.load( std::memory_order_relaxed );
			if ( style < 0 )
				break;
			void* override_mat = nullptr;
			if ( style > 0 ) {
				const int idx = style - 1;
				if ( idx >= 0 && idx < mat_style_max )
					override_mat = ( occluded ? g_chams.m_mat_invis[ idx ] : g_chams.m_mat_vis[ idx ] ).load( std::memory_order_relaxed );
			}
			const std::uint32_t rgba = grp.m_layers[ l ].m_rgba.load( std::memory_order_relaxed );
			for ( int i = 0; i < count; ++i ) {
				if ( !saved[ i ].m_match )
					continue;
				prims[ i ].m_material  = override_mat ? override_mat : saved[ i ].m_mat;
				prims[ i ].m_material2 = override_mat ? override_mat : saved[ i ].m_mat2;
				prims[ i ].m_rgba[ 0 ] = static_cast< std::uint8_t >( rgba & 0xFFu );
				prims[ i ].m_rgba[ 1 ] = static_cast< std::uint8_t >( ( rgba >> 8 ) & 0xFFu );
				prims[ i ].m_rgba[ 2 ] = static_cast< std::uint8_t >( ( rgba >> 16 ) & 0xFFu );
				prims[ i ].m_rgba[ 3 ] = static_cast< std::uint8_t >( ( rgba >> 24 ) & 0xFFu );
			}
			result = original( a1, a2, data, count, a5, a6, a7, a8 );
		}
	};

	if ( has_invis )
		run_pass( *invis_grp, true );

	if ( has_vis ) {
		run_pass( *vis_grp, false );
	} else {
		// No visible override: draw original model on top of occluded pass
		for ( int i = 0; i < count; ++i ) {
			prims[ i ].m_material  = saved[ i ].m_mat;
			prims[ i ].m_material2 = saved[ i ].m_mat2;
			std::memcpy( prims[ i ].m_rgba, saved[ i ].m_rgba, 4 );
		}
		result = original( a1, a2, data, count, a5, a6, a7, a8 );
	}

	for ( int i = 0; i < count; ++i ) {
		prims[ i ].m_material  = saved[ i ].m_mat;
		prims[ i ].m_material2 = saved[ i ].m_mat2;
		std::memcpy( prims[ i ].m_rgba, saved[ i ].m_rgba, 4 );
	}
	return true;
}

bool n_materials::chams_any_enabled( )
{
	return g_chams.m_enemy_enable.load( std::memory_order_relaxed ) || g_chams.m_local_enable.load( std::memory_order_relaxed );
}

bool n_materials::chams_wants_dual_pass( draw_primitive_t* prim )
{
	if ( !prim || !prim->m_material )
		return false;
	const int kind = classify_chams_material( prim->m_material );
	if ( kind != chams_kind_player || !g_chams.m_enemy_enable.load( std::memory_order_relaxed ) )
		return false;
	return has_active_layers( g_chams.m_enemy_vis ) && has_active_layers( g_chams.m_enemy_invis );
}

bool n_materials::chams_paint_prim( draw_primitive_t* prim, const bool occluded )
{
	if ( !prim || !prim->m_material )
		return false;
	const int kind = classify_chams_material( prim->m_material );
	if ( kind == chams_kind_none )
		return false;

	const chams_group_cfg_t* grp = nullptr;
	if ( kind == chams_kind_player ) {
		if ( !g_chams.m_enemy_enable.load( std::memory_order_relaxed ) )
			return false;
		grp = occluded ? &g_chams.m_enemy_invis : &g_chams.m_enemy_vis;
	} else {
		if ( occluded || !g_chams.m_local_enable.load( std::memory_order_relaxed ) )
			return false;
		if ( kind == chams_kind_arms )
			grp = &g_chams.m_arms;
		else if ( kind == chams_kind_sleeve )
			grp = &g_chams.m_sleeve;
		else if ( kind == chams_kind_weapon )
			grp = &g_chams.m_weapon;
	}
	if ( !grp )
		return false;

	const int style = grp->m_layers[ 0 ].m_style.load( std::memory_order_relaxed );
	if ( style < 0 )
		return false;

	if ( style > 0 ) {
		const int idx = style - 1;
		if ( idx >= 0 && idx < mat_style_max ) {
			if ( void* mat = ( occluded ? g_chams.m_mat_invis[ idx ] : g_chams.m_mat_vis[ idx ] ).load( std::memory_order_relaxed ) ) {
				prim->m_material  = mat;
				prim->m_material2 = mat;
			}
		}
	}
	const std::uint32_t rgba = grp->m_layers[ 0 ].m_rgba.load( std::memory_order_relaxed );
	prim->m_rgba[ 0 ]        = static_cast< std::uint8_t >( rgba & 0xFFu );
	prim->m_rgba[ 1 ]        = static_cast< std::uint8_t >( ( rgba >> 8 ) & 0xFFu );
	prim->m_rgba[ 2 ]        = static_cast< std::uint8_t >( ( rgba >> 16 ) & 0xFFu );
	prim->m_rgba[ 3 ]        = static_cast< std::uint8_t >( ( rgba >> 24 ) & 0xFFu );
	return true;
}
