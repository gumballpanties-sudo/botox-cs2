#include "materials.h"
#include "../../config/variables.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/* botox csgo chams ( draw_model_execute + chams.h draw_player / draw_layers ) on cs2: every layer = one more GeneratePrimitives call of
   the same scene object with its new primitives repainted ( velocity apply_layer ). enemy: occluded layers, then visible layers or
   the live model; first person arms ( sleeve prims = sleeve layers ) / weapon: their layers */
namespace
{
	enum e_chams_kind : int {
		kind_none = 0,
		kind_enemy,
		kind_arms,
		kind_weapon,
		kind_preview_occ, // menu esp preview twin right of the split: an enemy behind a wall
		kind_max
	};

	enum e_chams_mat_style : int {
		mat_style_flat = 0,
		mat_style_shaded,
		mat_style_wireframe,
		mat_style_glow,
		mat_style_metallic,
		mat_style_gloss,
		mat_style_gold,
		mat_style_damascus,
		mat_style_crystal,
		mat_style_wet,
		mat_style_max
	};

	/* opaque = layer alpha 255 ( lays depth, no inner parts through ); xqz = occluded pass */
	enum e_variant : int {
		variant_opaque = 0,
		variant_translucent,
		variant_xqz,
		variant_max
	};

	/* names never reused: a reinject without game restart gets the old material back from CreateMaterial */
	constexpr const char* k_style_names[ mat_style_max ]  = { "flat", "shaded", "wire", "glow", "metallic", "gloss", "gold", "damascus", "crystal", "wet" };
	constexpr const char* k_variant_names[ variant_max ] = { "op", "tr", "xqz" };

	struct layer_t {
		std::atomic< int > m_style{ -1 }; // 0 = original, >= 1 = 1 + e_chams_mat_style
		std::atomic< std::uint32_t > m_rgba{ 0xFFFFFFFFu };
	};

	/* packed: layers [ 0, count ) */
	struct group_t {
		layer_t m_layers[ chams_max_layers ]{ };
		std::atomic< int > m_count{ 0 };
	};

	constexpr int k_max_arms    = 4;
	constexpr int k_max_weapons = 8;

	struct shared_t {
		std::atomic< bool > m_enemy_enable{ false };
		std::atomic< bool > m_local_enable{ false };
		group_t m_enemy_vis;
		group_t m_enemy_invis;
		group_t m_arms;
		group_t m_sleeve;
		group_t m_weapon;

		std::atomic< void** > m_mats[ variant_max ][ mat_style_max ]{ };
		std::atomic< void** > m_none{ nullptr };

		/* entity index + 1, 0 = empty slot */
		std::atomic< int > m_enemies[ 64 ]{ };
		std::atomic< int > m_arms_index[ k_max_arms ]{ };
		std::atomic< int > m_weapon_index[ k_max_weapons ]{ };
		std::atomic< int > m_preview_vis{ 0 };
		std::atomic< int > m_preview_occ{ 0 };

		std::atomic< int > m_drawn[ kind_max ]{ };
	};

	shared_t g_chams{ };
	bool g_mats_created = false;

	/* textures all checked in pak01 12-05. old primary_white_color_tga_21186c76 / default_normal_tga_7652cb are gone = error checker */
	constexpr char k_white[]         = "materials/default/default_mask_tga_fde710a5.vtex";                   // sheen g_tColor, loads
	constexpr char k_normal[]        = "materials/default/default_normal_tga_f93ac262.vtex";                 // most used default normal
	constexpr char k_chrome_normal[] = "materials/dev/metalness_test_vmat_g_tnormal_a1e47e21.vtex";          // metalness_test.vmat, roughness 0
	constexpr char k_damascus[]      = "materials/models/weapons/customization/paints/antiqued/damascus_psd_cf544394.vtex";

	constexpr char k_kv3_header[] =
		"<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n{\n";

	/* botox csgo chams.h materials in cs2 shaders. combos / params checked against shaders_pc_dir.vpk features 12-05: csgo_unlitgeneric
	   has no F_WIREFRAME, csgo_effects no F_TRANSLUCENT, none has F_DISABLE_Z_WRITE; F_PAINT_VERTEX_COLORS = vertex paint stream
	   ( world meshes only ), on models it blacks csgo_complex out */
	std::string build_kv3( const int style, const int variant )
	{
		std::string kv  = k_kv3_header;
		const auto line = [ &kv ]( const char* key, const std::string& value ) { kv += "\t" + std::string( key ) + " = " + value + "\n"; };
		const auto tex  = [ &line ]( const char* key, const char* path ) { line( key, std::string( "resource:\"" ) + path + "\"" ); };

		const bool additive    = style == mat_style_glow || style == mat_style_metallic || style == mat_style_wet;
		const bool translucent = additive || variant != variant_opaque;

		if ( style == mat_style_wireframe ) {
			/* only shader with a wireframe combo ( geometry shader lines ); colour = instance tint */
			line( "shader", "\"tools_wireframe.vfx\"" );
			line( "F_WIREFRAME", "1" );
			if ( translucent )
				line( "F_TRANSLUCENT", "1" );
			if ( variant == variant_xqz )
				line( "F_NO_ZTEST", "1" );
			return kv + "}";
		}

		switch ( style ) {
		case mat_style_glow:
		case mat_style_metallic:
			/* glow = rim ( fresnel min 1 / max 0, velocity + ZOPA glow numbers ); metallic = flat additive, stock exp 0.001 */
			line( "shader", "\"csgo_effects.vfx\"" );
			line( "F_ADDITIVE_BLEND", "1" );
			line( "g_flColorBoost", style == mat_style_glow ? "20.0" : "1.0" );
			line( "g_flOpacityScale", style == mat_style_glow ? "0.6" : "1.0" );
			line( "g_flFresnelExponent", style == mat_style_glow ? "1.5" : "0.001" );
			line( "g_flFresnelFalloff", style == mat_style_glow ? "5.0" : "1.0" );
			line( "g_flFresnelMin", style == mat_style_glow ? "1.0" : "0.0" );
			line( "g_flFresnelMax", style == mat_style_glow ? "0.0" : "1.0" );
			tex( "g_tColor", k_white );
			tex( "g_tMask1", k_white );
			tex( "g_tMask2", k_white );
			tex( "g_tMask3", k_white );
			tex( "g_tSceneDepth", k_white );
			break;
		case mat_style_flat:
			line( "shader", "\"csgo_unlitgeneric.vfx\"" );
			if ( translucent )
				line( "F_BLEND_MODE", "1" );
			line( "g_flModelTintAmount", "1.0" );
			tex( "g_tColor", k_white );
			break;
		default: {
			/* shaded = vertexlit white; gloss = pearlescent phong; gold = csgo envmaptint .55 .3 .05 normalised; crystal = black base
			   + envmap = reflection only; wet = additive envmap + phong over the model */
			const bool metal  = style == mat_style_gold || style == mat_style_crystal || style == mat_style_wet;
			const bool chrome = metal || style == mat_style_gloss;
			line( "shader", "\"csgo_complex.vfx\"" );
			if ( style == mat_style_wet )
				line( "F_ADDITIVE_BLEND", "1" );
			line( "g_flModelTintAmount", "1.0" );
			line( "g_flMetalness", metal ? "1.0" : "0.0" );
			if ( style == mat_style_gold )
				line( "g_vColorTint", "[1.0, 0.545, 0.091, 1.0]" );
			tex( "g_tColor", style == mat_style_damascus ? k_damascus : k_white );
			tex( "g_tNormal", chrome ? k_chrome_normal : k_normal );
			tex( "g_tAmbientOcclusion", k_white );
			break;
		}
		}

		if ( style != mat_style_gold )
			line( "g_vColorTint", "[1.0, 1.0, 1.0, 1.0]" );
		if ( translucent )
			line( "F_TRANSLUCENT", "1" );
		if ( variant == variant_xqz ) {
			line( "F_DISABLE_Z_BUFFERING", "1" );
			line( "F_DISABLE_Z_WRITE", "1" );
		}
		return kv + "}";
	}

	/* additive black = draws nothing: the extra passes of a part with fewer layers than its object's other part */
	std::string build_none_kv3( )
	{
		std::string kv = k_kv3_header;
		kv += "\tshader = \"csgo_effects.vfx\"\n\tF_ADDITIVE_BLEND = 1\n\tF_TRANSLUCENT = 1\n\tg_vColorTint = [0.0, 0.0, 0.0, 0.0]\n"
		      "\tg_flColorBoost = 0.0\n\tg_flOpacityScale = 0.0\n\tg_flFresnelExponent = 0.001\n\tg_flFresnelFalloff = 1.0\n"
		      "\tg_flFresnelMin = 0.0\n\tg_flFresnelMax = 1.0\n";
		for ( const char* key : { "g_tColor", "g_tMask1", "g_tMask2", "g_tMask3" } )
			kv += std::string( "\t" ) + key + " = resource:\"" + k_white + "\"\n";
		return kv + "}";
	}

	/* menu ids = botox csgo e_chams_material. lsd / two tone / atlas / grid / glass were d3d9 pixel shaders: nearest kv3 look */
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
		case 5: return 1 + mat_style_metallic;
		case 6:
		case 16: return 1 + mat_style_gloss;
		case 8: return 1 + mat_style_gold;
		case 9: return 1 + mat_style_damascus;
		case 10:
		case 25: return 1 + mat_style_crystal;
		case 11: return 1 + mat_style_wet;
		default: return 1 + mat_style_shaded;
		}
	}

	/* csgo draw_layers skips empty slots, keeps order */
	void sync_group( group_t& dst, const std::vector< int >& layers, const std::vector< c_color >& colors )
	{
		int n = 0;
		for ( std::size_t i = 0; i < layers.size( ) && n < chams_max_layers; ++i ) {
			const int style = map_menu_material( layers[ i ] );
			if ( style < 0 )
				continue;
			const c_color c          = i < colors.size( ) ? colors[ i ] : c_color( 255, 255, 255, 255 );
			const std::uint32_t rgba = static_cast< std::uint32_t >( c[ 0 ] ) | ( static_cast< std::uint32_t >( c[ 1 ] ) << 8 ) |
			                           ( static_cast< std::uint32_t >( c[ 2 ] ) << 16 ) | ( static_cast< std::uint32_t >( c[ 3 ] ) << 24 );
			dst.m_layers[ n ].m_style.store( style, std::memory_order_relaxed );
			dst.m_layers[ n ].m_rgba.store( rgba, std::memory_order_relaxed );
			++n;
		}
		dst.m_count.store( n, std::memory_order_relaxed );
	}

	bool holds( const std::atomic< int >* slots, const int n, const int key )
	{
		for ( int i = 0; i < n; ++i ) {
			if ( slots[ i ].load( std::memory_order_relaxed ) == key )
				return true;
		}
		return false;
	}

	int kind_of( const int owner )
	{
		const int key = owner + 1;
		if ( key == g_chams.m_preview_occ.load( std::memory_order_relaxed ) )
			return kind_preview_occ;
		if ( g_chams.m_enemy_enable.load( std::memory_order_relaxed ) ) {
			if ( holds( g_chams.m_enemies, 64, key ) || key == g_chams.m_preview_vis.load( std::memory_order_relaxed ) )
				return kind_enemy;
		}
		if ( g_chams.m_local_enable.load( std::memory_order_relaxed ) ) {
			if ( holds( g_chams.m_arms_index, k_max_arms, key ) )
				return kind_arms;
			if ( holds( g_chams.m_weapon_index, k_max_weapons, key ) )
				return kind_weapon;
		}
		return kind_none;
	}

	/* what one pass does to a part's primitives. keep = untouched ( the live model ) */
	struct pick_t {
		void* m_material; // nullptr = keep the prim's material, only recolour
		std::uint32_t m_rgba;
		bool m_keep;
	};

	pick_t pick_layer( const group_t& grp, const int layer, const bool occluded )
	{
		const pick_t keep{ nullptr, 0, true };
		void* const none = n_materials::handle_material( g_chams.m_none.load( std::memory_order_relaxed ) );
		const pick_t hide{ none, 0, !none };

		const int count = grp.m_count.load( std::memory_order_relaxed );
		if ( layer >= count )
			return count == 0 && layer == 0 ? keep : hide;

		const int style          = grp.m_layers[ layer ].m_style.load( std::memory_order_relaxed );
		const std::uint32_t rgba = grp.m_layers[ layer ].m_rgba.load( std::memory_order_relaxed );
		if ( style <= 0 )
			return { nullptr, rgba, false };

		const int variant = occluded ? variant_xqz : ( rgba >> 24 ) >= 255 ? variant_opaque : variant_translucent;
		void* const mat   = style - 1 < mat_style_max ? n_materials::handle_material( g_chams.m_mats[ variant ][ style - 1 ].load( std::memory_order_relaxed ) ) : nullptr;
		if ( !mat )
			return layer == 0 ? keep : hide;
		return { mat, rgba, false };
	}

	bool is_sleeve( void* material )
	{
		const char* name = material ? n_materials::material_name( material ) : nullptr;
		return name && std::strstr( name, "sleeve" );
	}

	void paint_one( n_materials::draw_primitive_t* prim, const pick_t& main, const pick_t& alt, const bool split )
	{
		const pick_t& p = split && is_sleeve( prim->m_material ) ? alt : main;
		if ( p.m_keep )
			return;
		if ( p.m_material ) {
			prim->m_material  = p.m_material;
			prim->m_material2 = p.m_material;
		}
		std::memcpy( prim->m_rgba, &p.m_rgba, 4 );
	}

	void seh_paint( n_materials::output_buffer_t* buffer, const int from, const int to, n_materials::prim_vector_t* dispatch, const int dispatch_from,
	                const pick_t& main, const pick_t& alt, const bool split )
	{
		__try {
			for ( int i = from; i < to; ++i )
				paint_one( buffer->at( i ), main, alt, split );
			if ( dispatch ) {
				for ( int i = dispatch_from; i < dispatch->m_size; ++i )
					paint_one( &dispatch->m_memory[ i ], main, alt, split );
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void* run_pass( n_materials::fn_generate_t original, void* desc, void* object, void* view, n_materials::output_buffer_t* buffer,
	                const group_t& main, const group_t* alt, const int layer, const bool occluded )
	{
		const int before                         = n_materials::buffer_count( buffer );
		n_materials::prim_vector_t* const dispatch = n_materials::dispatch_prims( buffer );
		const int dispatch_before                = dispatch ? dispatch->m_size : 0;

		void* const result = original( desc, object, view, buffer );

		const int after = n_materials::buffer_count( buffer );
		if ( before < 0 || after < before )
			return result;
		const pick_t a = pick_layer( main, layer, occluded );
		const pick_t b = alt ? pick_layer( *alt, layer, occluded ) : a;
		seh_paint( buffer, before, after, dispatch, dispatch_before, a, b, alt != nullptr );
		return result;
	}

	/* game thread: enemy pawns ( csgo is_valid_enemy: alive, other team, not local ) */
	int update_enemies( )
	{
		int found             = 0;
		C_CSPlayerPawn* local = n_materials::local_pawn( );
		if ( local && EntitySystem::pEntitySystem && g_chams.m_enemy_enable.load( std::memory_order_relaxed ) ) {
			const int local_team = local->GetTeamNum( );
			for ( int index = 1; index <= 64 && found < 64; index++ ) {
				auto* controller   = reinterpret_cast< CCSPlayerController* >( EntitySystem::GetEntityByIndex( index ) );
				C_BaseEntity* pawn = controller ? EntitySystem::GetEntityByHandle( controller->GetPawnHandle( ) ) : nullptr;
				if ( !pawn || pawn == local || !pawn->IsEntityPlayer( ) || pawn->GetHealth( ) <= 0 || pawn->GetTeamNum( ) == local_team )
					continue;
				g_chams.m_enemies[ found++ ].store( EntitySystem::GetEntityIndex( pawn ) + 1, std::memory_order_relaxed );
			}
		}
		for ( int i = found; i < 64; i++ )
			g_chams.m_enemies[ i ].store( 0, std::memory_order_relaxed );
		return found;
	}

	/* game thread: first person models exist only for the local view */
	void update_hud_models( int& arms, int& weapons )
	{
		arms = weapons = 0;
		if ( EntitySystem::pEntitySystem && g_chams.m_local_enable.load( std::memory_order_relaxed ) ) {
			const int highest = EntitySystem::GetHighestEntityIndex( );
			for ( int index = 65; index <= highest; index++ ) {
				C_BaseEntity* entity = EntitySystem::GetEntityByIndex( index );
				const char* name     = entity ? n_materials::class_name( entity ) : nullptr;
				if ( !name )
					continue;
				if ( arms < k_max_arms && std::strcmp( name, "C_CS2HudModelArms" ) == 0 )
					g_chams.m_arms_index[ arms++ ].store( index + 1, std::memory_order_relaxed );
				else if ( weapons < k_max_weapons && std::strcmp( name, "C_CS2HudModelWeapon" ) == 0 )
					g_chams.m_weapon_index[ weapons++ ].store( index + 1, std::memory_order_relaxed );
			}
		}
		for ( int i = arms; i < k_max_arms; i++ )
			g_chams.m_arms_index[ i ].store( 0, std::memory_order_relaxed );
		for ( int i = weapons; i < k_max_weapons; i++ )
			g_chams.m_weapon_index[ i ].store( 0, std::memory_order_relaxed );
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
		/* damascus / chrome normal are not map resident: unloaded vtex = error checker ( sheen band same ) */
		for ( const char* vtex : { k_white, k_normal, k_chrome_normal, k_damascus } )
			precache( vtex, 'xetv' );
		for ( int style = 0; style < mat_style_max; ++style ) {
			for ( int variant = 0; variant < variant_max; ++variant ) {
				char name[ 96 ];
				std::snprintf( name, sizeof( name ), "materials/botox/chm_%s_%s.vmat", k_style_names[ style ], k_variant_names[ variant ] );
				g_chams.m_mats[ variant ][ style ].store( create_material( name, build_kv3( style, variant ).c_str( ) ), std::memory_order_relaxed );
			}
		}
		g_chams.m_none.store( create_material( "materials/botox/chm_none.vmat", build_none_kv3( ).c_str( ) ), std::memory_order_relaxed );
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

	const int enemies = update_enemies( );

	/* weapons get picked up / dropped: rescan twice a second */
	static int s_frame = 0, s_arms = -1, s_weapons = -1, s_enemies = -1, s_drawn_seen = 0;
	if ( ++s_frame % 30 == 1 ) {
		int arms = 0, weapons = 0;
		update_hud_models( arms, weapons );
		const int drawn = g_chams.m_drawn[ kind_enemy ].load( ) + g_chams.m_drawn[ kind_arms ].load( ) + g_chams.m_drawn[ kind_weapon ].load( );
		const bool drawn_news = s_frame % 600 == 1 && drawn != s_drawn_seen;
		if ( arms != s_arms || weapons != s_weapons || enemies != s_enemies || drawn_news ) {
			s_drawn_seen = drawn;
			s_arms    = arms;
			s_weapons = weapons;
			s_enemies = enemies;
			MESSAGE_INFO( "[f_materials] chams targets: enemies %d arms %d weapons %d, drawn so far enemy %d arms %d weapon %d", enemies, arms, weapons,
			              g_chams.m_drawn[ kind_enemy ].load( ), g_chams.m_drawn[ kind_arms ].load( ), g_chams.m_drawn[ kind_weapon ].load( ) );
		}
	}
}

void n_materials::chams_set_preview( const int vis, const int occ )
{
	g_chams.m_preview_vis.store( vis + 1, std::memory_order_relaxed );
	g_chams.m_preview_occ.store( occ + 1, std::memory_order_relaxed );
}

bool n_materials::chams_generate( const fn_generate_t original, void* desc, void* object, void* view, output_buffer_t* buffer, const int owner,
                                  void*& result )
{
	if ( g_ctx.m_unloading )
		return false;
	const int kind = kind_of( owner );
	if ( kind == kind_none )
		return false;

	/* behind a wall only the occluded layers show; none = nothing at all */
	if ( kind == kind_preview_occ ) {
		const int count = g_chams.m_enemy_enable.load( std::memory_order_relaxed ) ? g_chams.m_enemy_invis.m_count.load( std::memory_order_relaxed ) : 0;
		for ( int layer = 0; layer < count; ++layer )
			result = run_pass( original, desc, object, view, buffer, g_chams.m_enemy_invis, nullptr, layer, true );
		g_chams.m_drawn[ kind ].fetch_add( 1, std::memory_order_relaxed );
		return true;
	}

	const group_t* vis   = &g_chams.m_weapon;
	const group_t* invis = nullptr;
	const group_t* alt   = nullptr;
	if ( kind == kind_enemy ) {
		vis   = &g_chams.m_enemy_vis;
		invis = &g_chams.m_enemy_invis;
	} else if ( kind == kind_arms ) {
		vis = &g_chams.m_arms;
		alt = &g_chams.m_sleeve;
	}

	const int invis_count = invis ? invis->m_count.load( std::memory_order_relaxed ) : 0;
	const int vis_count   = ( std::max )( vis->m_count.load( std::memory_order_relaxed ), alt ? alt->m_count.load( std::memory_order_relaxed ) : 0 );
	if ( !invis_count && !vis_count )
		return false;

	for ( int layer = 0; layer < invis_count; ++layer )
		result = run_pass( original, desc, object, view, buffer, *invis, nullptr, layer, true );

	if ( vis_count ) {
		for ( int layer = 0; layer < vis_count; ++layer )
			result = run_pass( original, desc, object, view, buffer, *vis, alt, layer, false );
	} else
		result = original( desc, object, view, buffer );

	g_chams.m_drawn[ kind ].fetch_add( 1, std::memory_order_relaxed );
	return true;
}
