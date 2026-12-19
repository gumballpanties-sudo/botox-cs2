#define NOMINMAX
#include "vp_items.h"
#include "esp_weapons.h"
#include "../../config/variables.h"
#include "../../menu/menu_deps.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

namespace
{
	struct offsets_t {
		std::uint32_t identity, designer, owner, dormant, parent, rotation, scale, clip, reserve;
		std::uint32_t observer_services, observer_target;
		std::uint32_t c4_blow, c4_defused, c4_exploded, c4_site, c4_being_defused, c4_timer_length;
	};

	const offsets_t& offsets( )
	{
		static const offsets_t o = [ ] {
			offsets_t r{ };
			r.identity          = SchemaManager::FindOffsetIn( "CEntityInstance", "m_pEntity" );
			r.designer          = SchemaManager::FindOffsetIn( "CEntityIdentity", "m_designerName" );
			r.owner             = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_hOwnerEntity" );
			r.dormant           = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_bDormant" );
			r.parent            = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_pParent" );
			r.rotation          = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_angAbsRotation" );
			r.scale             = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_flAbsScale" );
			r.clip              = SchemaManager::FindOffsetIn( "C_BasePlayerWeapon", "m_iClip1" );
			r.reserve           = SchemaManager::FindOffsetIn( "C_BasePlayerWeapon", "m_pReserveAmmo" );
			r.observer_services = SchemaManager::FindOffsetIn( "C_BasePlayerPawn", "m_pObserverServices" );
			r.observer_target   = SchemaManager::FindOffsetIn( "CPlayer_ObserverServices", "m_hObserverTarget" );
			r.c4_blow           = SchemaManager::FindOffsetIn( "C_PlantedC4", "m_flC4Blow" );
			r.c4_defused        = SchemaManager::FindOffsetIn( "C_PlantedC4", "m_bBombDefused" );
			r.c4_exploded       = SchemaManager::FindOffsetIn( "C_PlantedC4", "m_bHasExploded" );
			r.c4_site           = SchemaManager::FindOffsetIn( "C_PlantedC4", "m_nBombSite" );
			r.c4_being_defused  = SchemaManager::FindOffsetIn( "C_PlantedC4", "m_bBeingDefused" );
			r.c4_timer_length   = SchemaManager::FindOffsetIn( "C_PlantedC4", "m_flTimerLength" );
			MESSAGE_INFO( "[vp_items] offsets identity %u designer %u owner %u dormant %u parent %u rot %u scale %u clip %u reserve %u obs %u/%u c4 %u %u %u %u %u %u",
			              r.identity, r.designer, r.owner, r.dormant, r.parent, r.rotation, r.scale, r.clip, r.reserve, r.observer_services, r.observer_target,
			              r.c4_blow, r.c4_defused, r.c4_exploded, r.c4_site, r.c4_being_defused, r.c4_timer_length );
			return r;
		}( );
		return o;
	}

	template< typename T >
	T rd( const void* base, const std::uint32_t off, const T fallback = T{ } )
	{
		if ( !base || !off )
			return fallback;
		return *reinterpret_cast< const T* >( reinterpret_cast< std::uintptr_t >( base ) + off );
	}

	bool seh_designer( const void* entity, const std::uint32_t identity_off, const std::uint32_t designer_off, char* out, const std::size_t size )
	{
		out[ 0 ] = 0;
		if ( !entity || !identity_off || !designer_off )
			return false;
		__try {
			const std::uintptr_t identity = *reinterpret_cast< const std::uintptr_t* >( reinterpret_cast< std::uintptr_t >( entity ) + identity_off );
			if ( !identity )
				return false;
			const char* const str = *reinterpret_cast< const char* const* >( identity + designer_off );
			if ( !str )
				return false;
			std::size_t i = 0;
			for ( ; i + 1 < size && str[ i ]; ++i )
				out[ i ] = str[ i ];
			out[ i ] = 0;
			return i > 0;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			out[ 0 ] = 0;
			return false;
		}
	}

	/* velocity item.overlay / glow / chams get_item_group */
	int group_of( const char* cls )
	{
		static constexpr struct { const char* cls; int group; } k_table[] = {
			{ "C_DEagle", 0 }, { "C_WeaponElite", 0 }, { "C_WeaponFiveSeven", 0 }, { "C_WeaponGlock", 0 }, { "C_WeaponHKP2000", 0 },
			{ "C_WeaponUSPSilencer", 0 }, { "C_WeaponP250", 0 }, { "C_WeaponCZ75a", 0 }, { "C_WeaponTec9", 0 }, { "C_WeaponRevolver", 0 },
			{ "C_WeaponMAC10", 1 }, { "C_WeaponMP5SD", 1 }, { "C_WeaponMP7", 1 }, { "C_WeaponMP9", 1 }, { "C_WeaponBizon", 1 }, { "C_WeaponP90", 1 },
			{ "C_WeaponUMP45", 1 },
			{ "C_AK47", 2 }, { "C_WeaponM4A1", 2 }, { "C_WeaponM4A1Silencer", 2 }, { "C_WeaponAug", 2 }, { "C_WeaponFamas", 2 }, { "C_WeaponGalilAR", 2 },
			{ "C_WeaponSG556", 2 },
			{ "C_WeaponNOVA", 3 }, { "C_WeaponSawedoff", 3 }, { "C_WeaponXM1014", 3 }, { "C_WeaponMag7", 3 },
			{ "C_WeaponAWP", 4 }, { "C_WeaponG3SG1", 4 }, { "C_WeaponSCAR20", 4 }, { "C_WeaponSSG08", 4 }, { "C_WeaponM249", 4 }, { "C_WeaponNegev", 4 },
			{ "C_HEGrenade", 5 }, { "C_Flashbang", 5 }, { "C_SmokeGrenade", 5 }, { "C_MolotovGrenade", 5 }, { "C_IncendiaryGrenade", 5 },
			{ "C_DecoyGrenade", 5 }, { "C_C4", 5 }, { "C_WeaponTaser", 5 }, { "C_Item_Healthshot", 5 }, { "C_Knife", 5 },
		};
		/* game thread. keyed by the class's own name string ( lives as long as client.dll ): 40 strcmp per entity per frame otherwise */
		static std::unordered_map< const char*, int > known;
		const auto [ it, fresh ] = known.try_emplace( cls, -1 );
		if ( fresh )
			for ( const auto& e : k_table )
				if ( std::strcmp( cls, e.cls ) == 0 )
					it->second = e.group;
		return it->second;
	}

	/* mori CEntityCache GROUND_PICKUP + collect_item names */
	const char* pickup_name( const char* designer )
	{
		if ( !std::strcmp( designer, "item_defuser" ) || !std::strcmp( designer, "item_cutters" ) )
			return "defuse kit";
		if ( !std::strcmp( designer, "item_kevlar" ) )
			return "kevlar";
		if ( !std::strcmp( designer, "item_assaultsuit" ) )
			return "kevlar + helmet";
		if ( !std::strcmp( designer, "item_heavyassaultsuit" ) )
			return "heavy armor";
		return nullptr;
	}

	struct group_vars_t {
		std::uint32_t esp, display, max_distance, text_color, icon_color, glow, glow_color, chams, layers, colors, occ_layers, occ_colors;
	};

#define VP_GROUP( g )                                                                                                                                      \
	{ g_variables.m_vp_items_group_esp_##g, g_variables.m_vp_items_group_esp_##g##_display, g_variables.m_vp_items_group_esp_##g##_max_distance,           \
	  g_variables.m_vp_items_group_esp_##g##_text_color, g_variables.m_vp_items_group_esp_##g##_icon_color, g_variables.m_vp_items_group_glow_##g,         \
	  g_variables.m_vp_items_group_glow_##g##_color, g_variables.m_vp_items_group_chams_##g, g_variables.m_vp_items_group_chams_##g##_layers,             \
	  g_variables.m_vp_items_group_chams_##g##_colors, g_variables.m_vp_items_group_chams_##g##_occluded_layers,                                          \
	  g_variables.m_vp_items_group_chams_##g##_occluded_colors }

	const group_vars_t& group_vars( const int group )
	{
		static const group_vars_t v[ n_vp_items::k_groups ] = { VP_GROUP( pistol ), VP_GROUP( smg ),    VP_GROUP( rifle ),
		                                                        VP_GROUP( shotgun ), VP_GROUP( sniper ), VP_GROUP( utility ) };
		return v[ std::clamp( group, 0, n_vp_items::k_groups - 1 ) ];
	}
#undef VP_GROUP

	CGameSceneNode* live_node( C_BaseEntity* entity, const offsets_t& o )
	{
		CGameSceneNode* const node = entity ? entity->GetSceneNode( ) : nullptr;
		return node && !rd< bool >( node, o.dormant ) ? node : nullptr;
	}

	bool unowned( C_BaseEntity* entity, const offsets_t& o )
	{
		return !C_BaseHandle( rd< std::uint32_t >( entity, o.owner, 0xFFFFFFFFu ) ).IsValid( );
	}

	/* mori pickup_geometry, collision fallback ( botox has no hitbox surrounding box ): oriented by abs rotation + scale */
	struct geometry_t {
		Vector3D center{ }, along{ };
		bool has_bounds = false;
	};

	bool usable_item_bounds( const Vector3D& mins, const Vector3D& maxs )
	{
		const float a[ 3 ] = { mins.x, mins.y, mins.z }, b[ 3 ] = { maxs.x, maxs.y, maxs.z };
		for ( int i = 0; i < 3; ++i ) {
			if ( !std::isfinite( a[ i ] ) || !std::isfinite( b[ i ] ) || b[ i ] < a[ i ] || b[ i ] - a[ i ] > 256.f )
				return false;
		}
		const float dx = b[ 0 ] - a[ 0 ], dy = b[ 1 ] - a[ 1 ], dz = b[ 2 ] - a[ 2 ];
		return dx * dx + dy * dy + dz * dz > 1.f;
	}

	geometry_t item_geometry( C_BaseEntity* item, CGameSceneNode* node, const offsets_t& o )
	{
		geometry_t g{ };
		Vector3D mins{ }, maxs{ };
		if ( CCollisionProperty* const col = item->GetCollisionProperty( ) ) {
			mins         = col->GetMins( );
			maxs         = col->GetMaxs( );
			g.has_bounds = usable_item_bounds( mins, maxs );
		}
		if ( !g.has_bounds )
			mins = maxs = Vector3D{ };

		Vector3D x( 1.f, 0.f, 0.f ), y( 0.f, 1.f, 0.f ), z( 0.f, 0.f, 1.f );
		const Vector3D ang = rd< Vector3D >( node, o.rotation );
		if ( o.rotation && std::isfinite( ang.x ) && std::isfinite( ang.y ) && std::isfinite( ang.z ) ) {
			constexpr float k_rad = 3.14159265f / 180.f;
			const float sp = std::sin( ang.x * k_rad ), cp = std::cos( ang.x * k_rad );
			const float sy = std::sin( ang.y * k_rad ), cy = std::cos( ang.y * k_rad );
			const float sr = std::sin( ang.z * k_rad ), cr = std::cos( ang.z * k_rad );
			x = Vector3D( cp * cy, cp * sy, -sp );
			// AngleVectors right, negated: the model's +y points left
			y = Vector3D( -( -sr * sp * cy + cr * sy ), -( -sr * sp * sy - cr * cy ), -( -sr * cp ) );
			z = Vector3D( cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp );
		}
		float scale = rd< float >( node, o.scale, 1.f );
		if ( !std::isfinite( scale ) || scale <= 0.f || scale > 8.f )
			scale = 1.f;

		const Vector3D origin = node->GetAbsOrigin( );
		const Vector3D mid( ( mins.x + maxs.x ) * 0.5f, ( mins.y + maxs.y ) * 0.5f, ( mins.z + maxs.z ) * 0.5f );
		g.center = origin + ( x * mid.x + y * mid.y + z * mid.z ) * scale;
		const Vector3D ext( maxs.x - mins.x, maxs.y - mins.y, maxs.z - mins.z );
		const Vector3D longest = ext.x >= ext.y && ext.x >= ext.z ? x * ext.x : ext.y >= ext.z ? y * ext.y : z * ext.z;
		g.along = longest * ( 0.33f * scale );
		return g;
	}

	bool trace_clear( C_CSPlayerPawn* local, C_BaseEntity* item, const Vector3D& eye, const Vector3D& target )
	{
		CRay ray{ };
		CTraceFilter filter{ local, MASK_SHOT, 3, 15 };
		CGameTrace trace{ };
		__try {
			if ( !TraceManager::TraceShape( eye, target, &ray, &filter, &trace ) )
				return false;
			return trace.Entity == item || trace.Fraction >= 0.999f;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool item_visible( C_CSPlayerPawn* local, C_BaseEntity* item, const Vector3D& eye, const geometry_t& g )
	{
		if ( !local || local->GetHealth( ) <= 0 )
			return false;
		if ( trace_clear( local, item, eye, g.center ) )
			return true;
		return g.has_bounds && ( trace_clear( local, item, eye, g.center + g.along ) || trace_clear( local, item, eye, g.center - g.along ) );
	}

	/* mori collect_item gates: render distance, then visible only */
	bool passes( C_CSPlayerPawn* local, C_BaseEntity* item, CGameSceneNode* node, const offsets_t& o, bool* visible_out = nullptr )
	{
		const Vector3D eye     = local->GetEyePosition( );
		const Vector3D d       = node->GetAbsOrigin( ) - eye;
		const float dist_sq    = d.x * d.x + d.y * d.y + d.z * d.z;
		const int render_dist  = GET_VARIABLE( g_variables.m_vp_items_render_distance, int );
		if ( !std::isfinite( dist_sq ) || ( render_dist > 0 && dist_sq > static_cast< float >( render_dist ) * static_cast< float >( render_dist ) ) )
			return false;
		const bool need_vis = GET_VARIABLE( g_variables.m_vp_items_visible_only, bool ) || visible_out;
		const bool visible  = need_vis && item_visible( local, item, eye, item_geometry( item, node, o ) );
		if ( visible_out )
			*visible_out = visible;
		return !GET_VARIABLE( g_variables.m_vp_items_visible_only, bool ) || visible;
	}

	void push_box( std::vector< n_esp::esp_draw_cmd_t >& out, const float l, const float t, const float r, const float b )
	{
		const std::uint32_t col  = GET_VARIABLE( g_variables.m_dropped_weapons_box_color, c_color ).get_u32( );
		const std::uint32_t ocol = GET_VARIABLE( g_variables.m_dropped_weapons_box_outline_color, c_color ).get_u32( );
		const bool outline       = GET_VARIABLE( g_variables.m_dropped_weapons_box_outline, bool );
		if ( GET_VARIABLE( g_variables.m_dropped_weapons_box_corner, bool ) ) {
			if ( outline )
				n_esp::push_corner_rect( out, l, t, r, b, ocol, 3.f );
			n_esp::push_corner_rect( out, l, t, r, b, col, 1.f );
		} else {
			if ( outline )
				n_esp::push_rect( out, ImVec2( l - 1.f, t - 1.f ), ImVec2( r + 1.f, b + 1.f ), ocol, 1.f );
			n_esp::push_rect( out, ImVec2( l, t ), ImVec2( r, b ), col, 1.f );
		}
	}

	/* pickups ( defuse kit / armor ) in the dropped weapons look; their icons are not in the weapon icon font */
	void draw_pickup( C_CSPlayerPawn* local, C_BaseEntity* item, CGameSceneNode* node, const char* name, const offsets_t& o,
	                  std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		const bool glow = GET_VARIABLE( g_variables.m_dropped_weapons_glow, bool );
		bool visible    = false;
		if ( !passes( local, item, node, o, glow ? &visible : nullptr ) ) {
			n_esp::set_glow( item, false, { } );
			return;
		}
		if ( glow )
			n_esp::set_glow( item, true,
			                 visible ? GET_VARIABLE( g_variables.m_dropped_weapons_glow_vis_color, c_color )
			                         : GET_VARIABLE( g_variables.m_dropped_weapons_glow_invis_color, c_color ) );
		else
			n_esp::set_glow( item, false, { } );

		if ( !item->GetCollisionProperty( ) )
			return;
		BoundingBox bbox{ };
		if ( !Math::CalculateBoundingBox( item, bbox ) )
			return;
		const float l = static_cast< float >( bbox.x ), t = static_cast< float >( bbox.y );
		const float r = l + static_cast< float >( bbox.w ), b = t + static_cast< float >( bbox.h );
		if ( GET_VARIABLE( g_variables.m_dropped_weapons_box, bool ) )
			push_box( out, l, t, r, b );
		if ( GET_VARIABLE( g_variables.m_dropped_weapons_name, bool ) ) {
			const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_small, name );
			n_esp::push_text( out, n_esp::esp_font_small, ImVec2( ( l + r - sz.x ) * 0.5f, b + 2.f ), name,
			                  GET_VARIABLE( g_variables.m_dropped_weapons_name_color, c_color ).get_u32( ), 0xFF000000u, 2 );
		}
	}

	/* velocity item overlay add_label: icon over text at the origin */
	void draw_group_label( C_BaseEntity* item, const Vector3D& origin, const char* designer, const group_vars_t& gv,
	                       std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		Vector2D screen{ };
		if ( !Math::WorldToScreen( origin, screen ) )
			return;
		const int display     = GET_VARIABLE( gv.display, int );
		const bool show_icon  = display == 1 || display == 2;
		const bool show_text  = display == 0 || display == 2;
		float y               = screen.y;

		if ( show_icon ) {
			const auto info = n_esp::get_weapon_info( item->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( ) );
			if ( info.m_icon[ 0 ] ) {
				const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_icon, info.m_icon );
				n_esp::push_text( out, n_esp::esp_font_icon, ImVec2( std::floor( screen.x - sz.x * 0.5f ), std::floor( y ) ), info.m_icon,
				                  GET_VARIABLE( gv.icon_color, c_color ).get_u32( ), 0xFF000000u, 2 );
				y += sz.y + 1.f;
			}
		}
		if ( show_text ) {
			std::string name = designer;
			if ( name.rfind( "weapon_", 0 ) == 0 )
				name.erase( 0, 7 );
			const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_small, name.c_str( ) );
			n_esp::push_text( out, n_esp::esp_font_small, ImVec2( std::floor( screen.x - sz.x * 0.5f ), std::floor( y ) ), name,
			                  GET_VARIABLE( gv.text_color, c_color ).get_u32( ), 0xFF000000u, 2 );
		}
	}

	/* velocity other.overlay add_bomb: site / damage / timer pills + lethal vignette */
	C_BaseEntity* view_pawn( C_CSPlayerPawn* local, const offsets_t& o )
	{
		if ( local->GetHealth( ) > 0 )
			return local;
		void* const services = rd< void* >( local, o.observer_services );
		const C_BaseHandle target( rd< std::uint32_t >( services, o.observer_target, 0xFFFFFFFFu ) );
		return target.IsValid( ) ? EntitySystem::GetEntityByHandle( target ) : nullptr;
	}

	std::uint32_t rgba( const int r, const int g, const int b, const int a ) { return c_color( r, g, b, a ).get_u32( ); }

	void draw_bomb( C_CSPlayerPawn* local, C_BaseEntity* c4, const offsets_t& o, std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		if ( rd< bool >( c4, o.c4_defused ) )
			return;
		const float time_remaining = rd< float >( c4, o.c4_blow ) - GlobalVars::CurTime( );
		const bool is_exploding    = rd< bool >( c4, o.c4_exploded ) || time_remaining <= 0.f;
		if ( is_exploding && time_remaining < -2.f )
			return;
		const int bomb_site      = rd< int >( c4, o.c4_site );
		const bool being_defused = rd< bool >( c4, o.c4_being_defused );
		const float timer_length = rd< float >( c4, o.c4_timer_length );

		C_BaseEntity* const pawn = view_pawn( local, o );
		float damage             = 0.f;
		if ( pawn && pawn->GetSceneNode( ) && c4->GetSceneNode( ) ) {
			const Vector3D d       = c4->GetSceneNode( )->GetAbsOrigin( ) - pawn->GetSceneNode( )->GetAbsOrigin( );
			const float distance   = std::sqrt( d.x * d.x + d.y * d.y + d.z * d.z );
			constexpr float sigma  = 2275.f / 3.f;
			damage                 = 650.f * std::exp( -( distance * distance ) / ( 2.f * sigma * sigma ) );
			const int armor        = reinterpret_cast< C_CSPlayerPawn* >( pawn )->GetArmor( );
			if ( armor > 0 ) {
				float absorbed = damage * 0.5f;
				float cost     = ( damage - absorbed ) * 0.5f;
				if ( cost > static_cast< float >( armor ) ) {
					cost     = static_cast< float >( armor ) * 2.f;
					absorbed = damage - cost;
				}
				damage = absorbed;
			}
			damage = std::floor( damage );
		}
		const int dmg         = static_cast< int >( damage );
		const int health      = pawn ? pawn->GetHealth( ) : 0;
		const bool will_kill  = health <= dmg;

		constexpr int k_accent[ 3 ] = { 173, 192, 255 };
		std::uint32_t timer_col     = rgba( 255, 100, 100, 255 );
		int tr = 255, tg = 100, tb = 100;
		if ( !is_exploding ) {
			const float frac = timer_length > 0.f ? time_remaining / timer_length : 1.f;
			if ( frac > 0.5f ) {
				tr = k_accent[ 0 ], tg = k_accent[ 1 ], tb = k_accent[ 2 ];
			} else if ( frac > 0.2f ) {
				const float t = ( frac - 0.2f ) / 0.3f;
				tr = 255, tg = 200 + static_cast< int >( ( k_accent[ 1 ] - 200 ) * t ), tb = 140 + static_cast< int >( ( k_accent[ 2 ] - 140 ) * t );
			} else {
				const float t = frac / 0.2f;
				tr = 255, tg = 120 + static_cast< int >( 80 * t ), tb = 100 + static_cast< int >( 40 * t );
			}
			timer_col = rgba( tr, tg, tb, 255 );
		}

		constexpr float h = 24.f, top_offset = 175.f, r = 8.f, inner_r = 6.f, inner_pad = 2.f, text_pad_x = 8.f, nudge = 0.5f, spacing = 2.f;
		const float inner_h = h - inner_pad * 2.f;
		const int font      = n_esp::esp_font_text;

		const char* const site_label = bomb_site == 0 ? "A plant" : "B plant";
		const ImVec2 site_sz         = n_esp::measure_text( font, site_label );
		const float site_w           = site_sz.x + text_pad_x * 2.f;

		char health_buf[ 16 ]{ };
		std::snprintf( health_buf, sizeof( health_buf ), "%+d", -dmg );
		const ImVec2 hv_sz          = n_esp::measure_text( font, health_buf );
		const ImVec2 hu_sz          = n_esp::measure_text( font, " health" );
		const float health_w        = hv_sz.x + hu_sz.x + text_pad_x * 2.f;
		const c_color health_col    = will_kill ? GET_VARIABLE( g_variables.m_vp_items_bomb_lethal_color, c_color )
		                                        : GET_VARIABLE( g_variables.m_vp_items_bomb_safe_color, c_color );

		char timer_buf[ 16 ]{ };
		const char* timer_unit = " exploding";
		if ( is_exploding )
			std::snprintf( timer_buf, sizeof( timer_buf ), "0.0s" );
		else {
			std::snprintf( timer_buf, sizeof( timer_buf ), "%.1fs", time_remaining );
			timer_unit = being_defused ? " defusing" : " explosion";
		}
		const ImVec2 tv_sz  = n_esp::measure_text( font, timer_buf );
		const ImVec2 tu_sz  = n_esp::measure_text( font, timer_unit );
		const float timer_w = tv_sz.x + tu_sz.x + text_pad_x * 2.f;

		const float sw      = static_cast< float >( g_ctx.m_width );
		const float sh      = static_cast< float >( g_ctx.m_height );
		const float total_w = inner_pad + site_w + spacing + health_w + spacing + timer_w + inner_pad;
		const float x       = ( sw - total_w ) * 0.5f;
		const float y       = top_offset;

		const std::uint32_t window_bg = rgba( 35, 35, 40, 175 ), child_bg = rgba( 17, 17, 17, 82 );
		n_esp::push_rect_filled( out, ImVec2( x, y ), ImVec2( x + total_w, y + h ), window_bg, r );

		float cx = x + inner_pad;
		n_esp::push_rect_filled( out, ImVec2( cx, y + inner_pad ), ImVec2( cx + site_w, y + inner_pad + inner_h ), child_bg, inner_r );
		n_esp::push_text( out, font, ImVec2( cx + text_pad_x, y + ( h - site_sz.y ) * 0.5f + nudge ), site_label, rgba( k_accent[ 0 ], k_accent[ 1 ], k_accent[ 2 ], 255 ), 0, 0 );
		cx += site_w + spacing;

		n_esp::push_rect_filled( out, ImVec2( cx, y + inner_pad ), ImVec2( cx + health_w, y + inner_pad + inner_h ), child_bg, inner_r );
		n_esp::push_text( out, font, ImVec2( cx + text_pad_x, y + ( h - hv_sz.y ) * 0.5f + nudge ), health_buf, health_col.get_u32( ), 0, 0 );
		n_esp::push_text( out, font, ImVec2( cx + text_pad_x + hv_sz.x, y + ( h - hu_sz.y ) * 0.5f + nudge ), " health",
		                  rgba( health_col[ 0 ], health_col[ 1 ], health_col[ 2 ], 120 ), 0, 0 );
		cx += health_w + spacing;

		n_esp::push_rect_filled( out, ImVec2( cx, y + inner_pad ), ImVec2( cx + timer_w, y + inner_pad + inner_h ), child_bg, inner_r );
		n_esp::push_text( out, font, ImVec2( cx + text_pad_x, y + ( h - tv_sz.y ) * 0.5f + nudge ), timer_buf, timer_col, 0, 0 );
		n_esp::push_text( out, font, ImVec2( cx + text_pad_x + tv_sz.x, y + ( h - tu_sz.y ) * 0.5f + nudge ), timer_unit, rgba( tr, tg, tb, 120 ), 0, 0 );

		if ( !will_kill || is_exploding || !GET_VARIABLE( g_variables.m_vp_items_bomb_lethal_warning, bool ) )
			return;
		const c_color warn = GET_VARIABLE( g_variables.m_vp_items_bomb_lethal_warning_color, c_color );
		const float speed  = 2.f + ( 1.f - ( std::min )( timer_length > 0.f ? time_remaining / timer_length : 1.f, 1.f ) ) * 6.f;
		const float pulse  = ( std::sin( time_remaining * speed * 3.14159f ) + 1.f ) * 0.5f;
		const int alpha    = static_cast< int >( static_cast< float >( warn[ 3 ] ) * ( 0.4f + 0.6f * pulse ) );
		const std::uint32_t edge  = rgba( warn[ 0 ], warn[ 1 ], warn[ 2 ], alpha );
		const std::uint32_t clear = rgba( warn[ 0 ], warn[ 1 ], warn[ 2 ], 0 );
		constexpr float k_size    = 80.f;
		n_esp::push_gradient_rect( out, ImVec2( 0.f, 0.f ), ImVec2( sw, k_size ), edge, clear );
		n_esp::push_gradient_rect( out, ImVec2( 0.f, sh - k_size ), ImVec2( sw, sh ), clear, edge );
		// left / right edges: the draw list has no horizontal gradient cmd, 2 px steps
		constexpr int k_steps = 40;
		for ( int i = 0; i < k_steps; ++i ) {
			const std::uint32_t c = rgba( warn[ 0 ], warn[ 1 ], warn[ 2 ], static_cast< int >( alpha * ( 1.f - ( i + 0.5f ) / k_steps ) ) );
			const float x0        = i * ( k_size / k_steps );
			n_esp::push_rect_filled( out, ImVec2( x0, 0.f ), ImVec2( x0 + k_size / k_steps, sh ), c );
			n_esp::push_rect_filled( out, ImVec2( sw - x0 - k_size / k_steps, 0.f ), ImVec2( sw - x0, sh ), c );
		}
	}

	/* group glow set last paint ( index, entity ): cleared in begin before esp's own glow writes */
	struct glowed_t {
		int index;
		C_BaseEntity* entity;
	};
	std::vector< glowed_t > g_glowed;

	/* entity index -> item chams group + 1, read by render workers */
	constexpr int k_max_index = 0x8000;
	std::atomic< std::int8_t > g_chams_table[ k_max_index ]{ };
	std::vector< int > g_chams_set;

	void clear_chams_table( )
	{
		for ( const int index : g_chams_set )
			g_chams_table[ index ].store( 0, std::memory_order_relaxed );
		g_chams_set.clear( );
	}
}

void n_vp_items::begin( )
{
	const bool live = !g_ctx.m_unloading && Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) && C_CSPlayerPawn::GetLocalPlayer( );
	if ( live ) {
		for ( const auto& g : g_glowed ) {
			if ( EntitySystem::GetEntityByIndex( g.index ) == g.entity )
				n_esp::set_glow( g.entity, false, { } );
		}
	}
	g_glowed.clear( );
	if ( !live )
		clear_chams_table( );
}

bool n_vp_items::item_passes( C_CSPlayerPawn* local, C_BaseEntity* item )
{
	if ( !local || !item )
		return false;
	const offsets_t& o          = offsets( );
	CGameSceneNode* const node = item->GetSceneNode( );
	return node && passes( local, item, node, o );
}

void n_vp_items::draw_ammo( C_BaseEntity* weapon, const std::uint16_t def_idx, const float l, const float t, const float r, const float b, float y,
                            std::vector< n_esp::esp_draw_cmd_t >& out )
{
	const bool bar  = GET_VARIABLE( g_variables.m_vp_items_ammo_bar, bool );
	const bool text = GET_VARIABLE( g_variables.m_vp_items_ammo_text, bool );
	if ( !weapon || ( !bar && !text ) )
		return;
	const auto info = n_esp::get_weapon_info( def_idx );
	if ( !info.m_is_gun && def_idx != 31 )
		return;
	const offsets_t& o = offsets( );
	const int max_clip = info.m_max_clip;
	const int clip     = rd< int >( weapon, o.clip, -1 );
	if ( clip < 0 || max_clip <= 0 )
		return;

	if ( bar ) {
		constexpr int k_sides[ 4 ] = { 1, 0, 2, 3 }; // menu bottom / top / left / right -> mori layout side
		const int side             = k_sides[ std::clamp( GET_VARIABLE( g_variables.m_vp_items_ammo_bar_position, int ), 0, 3 ) ];
		const float frac           = std::clamp( static_cast< float >( clip ) / static_cast< float >( max_clip ), 0.f, 1.f );
		ImVec2 mn, mx, fmn, fmx;
		if ( side < 2 ) {
			const float by = side == 0 ? t - 6.f - 2.f : y + 1.f;
			mn = ImVec2( l, by ), mx = ImVec2( r, by + 2.f );
			fmn = mn, fmx = ImVec2( l + ( r - l ) * frac, mx.y );
			if ( side == 1 )
				y += 6.f;
		} else {
			const float bx = side == 2 ? l - 5.f - 2.f : r + 5.f;
			mn = ImVec2( bx, t ), mx = ImVec2( bx + 2.f, b );
			fmn = ImVec2( bx, b - ( b - t ) * frac ), fmx = mx;
		}
		const std::uint32_t border = GET_VARIABLE( g_variables.m_vp_items_ammo_bar_outline_color, c_color ).get_u32( );
		n_esp::push_rect( out, mn, mx, border );
		n_esp::push_rect( out, ImVec2( mn.x - 1.f, mn.y - 1.f ), ImVec2( mx.x + 1.f, mx.y + 1.f ), border );
		if ( frac > 0.f ) {
			n_esp::push_rect( out, fmn, fmx, GET_VARIABLE( g_variables.m_vp_items_ammo_bar_color, c_color ).get_u32( ) );
			n_esp::push_rect( out, ImVec2( fmn.x - 1.f, fmn.y - 1.f ), ImVec2( fmx.x + 1.f, fmx.y + 1.f ), border );
		}
	}

	if ( text ) {
		std::string count = std::to_string( clip );
		const int reserve = rd< int >( weapon, o.reserve, 0 );
		if ( reserve > 0 )
			count += "/" + std::to_string( reserve );
		const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_small, count.c_str( ) );
		n_esp::push_text( out, n_esp::esp_font_small, ImVec2( ( l + r - sz.x ) * 0.5f, y ), count,
		                  GET_VARIABLE( g_variables.m_vp_items_ammo_text_color, c_color ).get_u32( ), 0xFF000000u, 2 );
	}
}

void n_vp_items::collect( C_CSPlayerPawn* local, const std::vector< Cache::Entities >& entities, std::vector< n_esp::esp_draw_cmd_t >& out )
{
	/* render workers read the table mid-collect: keep last frame's entries, zero only those not set again */
	struct drop_stale_t {
		std::vector< int > m_prev;
		~drop_stale_t( )
		{
			for ( const int index : m_prev )
				if ( std::find( g_chams_set.begin( ), g_chams_set.end( ), index ) == g_chams_set.end( ) )
					g_chams_table[ index ].store( 0, std::memory_order_relaxed );
		}
	} drop_stale{ std::move( g_chams_set ) };
	g_chams_set.clear( );
	if ( !local )
		return;
	const offsets_t& o = offsets( );

	const bool pickups    = GET_VARIABLE( g_variables.m_dropped_weapons, bool );
	const bool group_esp  = GET_VARIABLE( g_variables.m_vp_items_group_esp, bool );
	const bool group_glow = GET_VARIABLE( g_variables.m_vp_items_group_glow, bool );
	const bool group_cham = GET_VARIABLE( g_variables.m_vp_items_group_chams, bool );
	const bool bomb       = GET_VARIABLE( g_variables.m_vp_items_bomb_panel, bool );
	if ( !pickups && !group_esp && !group_glow && !group_cham && !bomb )
		return;

	static bool s_logged_pickup = false, s_logged_group = false, s_logged_chams = false, s_logged_bomb = false;
	const Vector3D eye = local->GetEyePosition( );

	for ( const auto& entry : entities ) {
		C_BaseEntity* const e = entry.pBaseEntity;
		const char* const cls = entry.ClassName;
		if ( !e )
			continue;

		if ( bomb && !std::strcmp( cls, "C_PlantedC4" ) ) {
			draw_bomb( local, e, o, out );
			if ( !s_logged_bomb ) {
				s_logged_bomb = true;
				MESSAGE_INFO( "[vp_items] bomb panel: planted c4 index %d", entry.EntityIndex );
			}
			continue;
		}

		const int group = group_of( cls );
		if ( group < 0 ) {
			if ( !pickups || !unowned( e, o ) )
				continue;
			CGameSceneNode* const node = live_node( e, o );
			char designer[ 64 ];
			if ( !node || !seh_designer( e, o.identity, o.designer, designer, sizeof( designer ) ) )
				continue;
			const char* const name = pickup_name( designer );
			if ( !name )
				continue;
			if ( !s_logged_pickup ) {
				s_logged_pickup = true;
				MESSAGE_INFO( "[vp_items] first pickup: %s ( %s ) index %d", designer, cls, entry.EntityIndex );
			}
			draw_pickup( local, e, node, name, o, out );
			continue;
		}

		if ( !unowned( e, o ) )
			continue;
		const group_vars_t& gv     = group_vars( group );
		CGameSceneNode* const node = e->GetSceneNode( );
		if ( !node )
			continue;
		const bool parented = rd< void* >( node, o.parent ) != nullptr;

		if ( group_glow && !parented && GET_VARIABLE( gv.glow, bool ) ) {
			n_esp::set_glow( e, true, GET_VARIABLE( gv.glow_color, c_color ) );
			g_glowed.push_back( { entry.EntityIndex, e } );
		}

		if ( group_cham && !parented && GET_VARIABLE( gv.chams, bool ) && entry.EntityIndex > 0 && entry.EntityIndex < k_max_index ) {
			g_chams_table[ entry.EntityIndex ].store( static_cast< std::int8_t >( group + 1 ), std::memory_order_relaxed );
			g_chams_set.push_back( entry.EntityIndex );
			if ( !s_logged_chams ) {
				s_logged_chams = true;
				MESSAGE_INFO( "[vp_items] item chams: first target %s index %d group %d", cls, entry.EntityIndex, group );
			}
		}

		if ( group_esp && GET_VARIABLE( gv.esp, bool ) && !rd< bool >( node, o.dormant ) ) {
			const Vector3D origin = node->GetAbsOrigin( );
			const Vector3D d      = origin - eye;
			const float meters    = std::sqrt( d.x * d.x + d.y * d.y + d.z * d.z ) * 0.01905f;
			if ( meters > GET_VARIABLE( gv.max_distance, float ) )
				continue;
			char designer[ 64 ];
			if ( !seh_designer( e, o.identity, o.designer, designer, sizeof( designer ) ) )
				std::snprintf( designer, sizeof( designer ), "%s", cls );
			draw_group_label( e, origin, designer, gv, out );
			if ( !s_logged_group ) {
				s_logged_group = true;
				MESSAGE_INFO( "[vp_items] group esp: first label %s ( %s ) group %d", designer, cls, group );
			}
		}
	}
}

int n_vp_items::chams_group( const int index )
{
	if ( index <= 0 || index >= k_max_index )
		return -1;
	return g_chams_table[ index ].load( std::memory_order_relaxed ) - 1;
}

const std::vector< int >& n_vp_items::chams_layers( const int group, const bool occluded )
{
	const group_vars_t& gv = group_vars( group );
	return GET_VARIABLE( occluded ? gv.occ_layers : gv.layers, std::vector< int > );
}

const std::vector< c_color >& n_vp_items::chams_colors( const int group, const bool occluded )
{
	const group_vars_t& gv = group_vars( group );
	return GET_VARIABLE( occluded ? gv.occ_colors : gv.colors, std::vector< c_color > );
}
