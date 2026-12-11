#pragma once
#include "menu_internal.h"
#include "../features/esp/esp.h"
#include "../features/esp/inner_glow.h"

#include <algorithm>
#include <cmath>
#include <vector>

struct ID3D11ShaderResourceView;
namespace n_view {
	ID3D11ShaderResourceView* esp_preview_texture( int which );
	void esp_preview_set_yaw( float degrees );
}

inline float draw_esp_preview_window( const ImVec2& anchor, bool interactive )
{
	const ImVec2 body_size( 260.f, 400.f );
	const ImGuiStyle& style = ImGui::GetStyle( );
	const float padding     = style.WindowPadding.x;
	const ImVec2 size( body_size.x + 2.f * padding, menu_band_height + body_size.y + 2.f * padding );
	ImGui::SetNextWindowPos( anchor, ImGuiCond_Always );
	ImGui::SetNextWindowSize( size, ImGuiCond_Always );

	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar |
	                               ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove |
	                               ImGuiWindowFlags_NoSavedSettings | ( interactive ? 0 : ImGuiWindowFlags_NoInputs );
	if ( ImGui::Begin( "botox-esp-preview", nullptr, flags ) ) {
		ImDrawList* const list = ImGui::GetWindowDrawList( );
		const ImVec2 pos       = ImGui::GetWindowPos( );
		const ImVec2 end( pos.x + size.x, pos.y + size.y );
		ImGui::PushClipRect( pos, end, false );
		list->AddRectFilled( pos, ImVec2( end.x, pos.y + menu_band_height ), ImGui::GetColorU32( ImGuiCol_MenuBand ),
		                     style.WindowRounding, ImDrawFlags_RoundCornersTop );
		RenderFadedGradientLine( list, ImVec2( pos.x, pos.y + menu_band_height - 1.f ), ImVec2( size.x, 1.f ),
		                         ImGui::GetColorU32( ImGuiCol_Accent ) );

		ImFont* const font      = g_render.menu_font( true );
		const char* const title = "esp preview";
		const ImVec2 title_size = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, title );
		list->AddText( font, font->FontSize,
		               ImVec2( pos.x + ( size.x - title_size.x ) * 0.5f, pos.y + ( menu_band_height - title_size.y ) * 0.5f ),
		               ImGui::GetColorU32( ImGuiCol_Text ), title );

		const ImVec2 body( pos.x + padding, pos.y + menu_band_height + padding );
		const ImVec2 body_end( body.x + body_size.x, body.y + body_size.y );
		const float rounding = ImMax( style.WindowRounding - 2.f, 0.f );
		const int background = GET_VARIABLE( g_variables.m_vp_items_preview_background, int );
		if ( background == 0 )
			list->AddRectFilled( body, body_end, ImGui::GetColorU32( ImGuiCol_ChildBg ) | IM_COL32_A_MASK, rounding );
		else if ( background == 2 ) {
			constexpr float cell = 10.f;
			list->PushClipRect( body, body_end, true );
			for ( float cy = body.y; cy < body_end.y; cy += cell )
				for ( float cx = body.x; cx < body_end.x; cx += cell ) {
					const bool odd = ( ( static_cast< int >( ( cx - body.x ) / cell ) + static_cast< int >( ( cy - body.y ) / cell ) ) & 1 ) != 0;
					list->AddRectFilled( ImVec2( cx, cy ), ImVec2( cx + cell, cy + cell ), odd ? IM_COL32( 40, 40, 44, 230 ) : IM_COL32( 24, 24, 27, 230 ) );
				}
			list->PopClipRect( );
		}

		static float s_split = 0.96f;
		static bool s_drag   = false; // split handle; model does not turn

		// real agent from the game ( hidden panorama MapPlayerPreviewPanel ), null until its layer is live
		ID3D11ShaderResourceView* const agent = n_view::esp_preview_texture( 0 );
		// occluded twin: same agent behind a wall ( occluded chams / glow only ), drawn right of the split
		ID3D11ShaderResourceView* const twin = n_view::esp_preview_texture( 1 );

		const float split_x = body.x + body_size.x * s_split;
		if ( interactive ) {
			const ImVec2 mouse = ImGui::GetIO( ).MousePos;
			const bool hovered = mouse.x >= body.x && mouse.x <= body_end.x && mouse.y >= body.y && mouse.y <= body_end.y;
			if ( ImGui::IsMouseClicked( ImGuiMouseButton_Left ) && hovered ) {
				s_drag = std::fabs( mouse.x - split_x ) <= 8.f;
			} else if ( !ImGui::IsMouseDown( ImGuiMouseButton_Left ) ) {
				s_drag = false;
			}
			if ( s_drag )
				s_split = std::clamp( ( mouse.x - body.x ) / body_size.x, 0.04f, 0.96f );
		}
		n_view::esp_preview_set_yaw( 0.f );

		const float cx = body.x + body_size.x * 0.5f;
		const float cy = body.y + body_size.y * 0.5f;
		const float box_h = 220.f;

		// agent bounds inside the square layer ( ZOPA calibration for this camera / sequence ), retune here if the box drifts
		constexpr float k_agent_l = 0.24f, k_agent_r = 0.76f, k_agent_t = 0.08f, k_agent_b = 0.92f;
		const float agent_side = box_h / ( k_agent_b - k_agent_t );
		const float box_w      = agent ? agent_side * ( k_agent_r - k_agent_l ) : 110.f;

		const ImVec2 img_min( cx - agent_side * ( k_agent_l + k_agent_r ) * 0.5f, cy - box_h * 0.5f - agent_side * k_agent_t );
		const ImVec2 img_max( img_min.x + agent_side, img_min.y + agent_side );
		if ( agent ) {
			list->PushClipRect( body, ImVec2( split_x, body_end.y ), true );
			n_esp::draw_preview_glow( list, agent, img_min, img_max, true );
			list->AddImage( static_cast< ImTextureID >( agent ), img_min, img_max );
			list->PopClipRect( );
		}

		// live agent bones + panel camera ( esp.cpp update_preview ): esp projected the way the game drew the image, like botox csgo
		n_esp::preview_agent_t live{ };
		const bool bones = agent && n_esp::preview_agent( live );
		const auto dot   = [ ]( const Vector3D& a, const Vector3D& b ) { return a.x * b.x + a.y * b.y + a.z * b.z; };
		auto live_w2s    = [ & ]( const Vector3D& world, Vector2D& screen ) -> bool {
			const Vector3D d = world - live.cam_origin;
			const float z    = dot( d, live.cam_forward );
			if ( z < 1.f )
				return false;
			const float k = 0.5f / ( z * live.tan_half_fov ); // square layer: same fov both axes
			screen.x      = img_min.x + agent_side * ( 0.5f + dot( d, live.cam_right ) * k );
			screen.y      = img_min.y + agent_side * ( 0.5f - dot( d, live.cam_up ) * k );
			return true;
		};

		// Right side of split = occluded wall preview tint
		if ( s_split < 0.99f ) {
			list->AddRectFilled( ImVec2( split_x, body.y ), body_end, IM_COL32( 16, 18, 26, 220 ), rounding, ImDrawFlags_RoundCornersRight );
			if ( agent ) {
				list->PushClipRect( ImVec2( split_x, body.y ), body_end, true );
				// occluded glow from the visible agent's outline: the twin may draw nothing ( occluded chams off ), same pose + camera
				n_esp::draw_preview_glow( list, agent, img_min, img_max, false );
				if ( twin )
					list->AddImage( static_cast< ImTextureID >( twin ), img_min, img_max );
				list->PopClipRect( );
			}
		}

		if ( auto* glow = n_inner_glow::preview_overlay( agent, static_cast< unsigned int >( std::lround( agent_side ) ), ( split_x - img_min.x ) / agent_side ) ) {
			list->PushClipRect( body, body_end, true );
			list->AddImage( static_cast< ImTextureID >( glow ), img_min, img_max );
			list->PopClipRect( );
		}

		// agent turns in game ( live bones follow ); outline turns here. agent without bones = fractions, front only
		const float yaw   = 0.f;
		const float cos_y = std::cos( yaw );
		const float sin_y = std::sin( yaw );
		auto preview_w2s  = [ & ]( const Vector3D& world, Vector2D& screen ) -> bool {
			if ( bones )
				return live_w2s( world, screen );
			const float rx = world.x * cos_y - world.y * sin_y;
			const float rz = world.y * cos_y + world.x * sin_y;
			const float persp = 1.f / ( 1.f + rz * 0.0022f );
			screen.x = cx + rx * 2.9f * persp;
			screen.y = ( body.y + box_h * 0.5f + 90.f ) - ( world.z - 36.f ) * 2.9f * persp;
			return true;
		};

		// agent pose: ZOPA joint spots as box fractions ( x from centre, y from top ), run back through preview_w2s at yaw 0
		auto joint = [ & ]( const float fx, const float fy, const Vector3D& outline ) {
			return agent ? Vector3D( fx * box_w / 2.9f, 0.f, 36.f + ( box_h * 0.5f - fy * box_h ) / 2.9f ) : outline;
		};

		// Stylized 3D silhouette (head + torso + limbs)
		const Vector3D head = joint( 0.f, 0.13f, Vector3D( 0.f, 0.f, 64.f ) );
		const Vector3D neck = joint( 0.f, 0.22f, Vector3D( 0.f, 0.f, 54.f ) );
		const Vector3D chest = joint( 0.f, 0.32f, Vector3D( 0.f, 0.f, 44.f ) );
		const Vector3D pelvis = joint( 0.f, 0.52f, Vector3D( 0.f, 0.f, 32.f ) );
		const Vector3D l_sh = joint( -0.22f, 0.26f, Vector3D( -12.f, 0.f, 50.f ) ), r_sh = joint( 0.22f, 0.26f, Vector3D( 12.f, 0.f, 50.f ) );
		const Vector3D l_el = joint( -0.35f, 0.38f, Vector3D( -16.f, 2.f, 36.f ) ), r_el = joint( 0.32f, 0.38f, Vector3D( 16.f, 2.f, 36.f ) );
		const Vector3D l_ha = joint( -0.28f, 0.48f, Vector3D( -14.f, 6.f, 24.f ) ), r_ha = joint( 0.20f, 0.46f, Vector3D( 14.f, 6.f, 24.f ) );
		const Vector3D l_hip = joint( -0.16f, 0.55f, Vector3D( -7.f, 0.f, 30.f ) ), r_hip = joint( 0.16f, 0.55f, Vector3D( 7.f, 0.f, 30.f ) );
		const Vector3D l_kn = joint( -0.20f, 0.72f, Vector3D( -8.f, 2.f, 16.f ) ), r_kn = joint( 0.22f, 0.72f, Vector3D( 8.f, 2.f, 16.f ) );
		const Vector3D l_ft = joint( -0.25f, 0.96f, Vector3D( -9.f, 0.f, 2.f ) ), r_ft = joint( 0.28f, 0.96f, Vector3D( 9.f, 0.f, 2.f ) );

		const std::pair< Vector3D, Vector3D > skel_pairs[] = {
			{ head, neck }, { neck, chest }, { chest, pelvis },
			{ chest, l_sh }, { l_sh, l_el }, { l_el, l_ha },
			{ chest, r_sh }, { r_sh, r_el }, { r_el, r_ha },
			{ pelvis, l_hip }, { l_hip, l_kn }, { l_kn, l_ft },
			{ pelvis, r_hip }, { r_hip, r_kn }, { r_kn, r_ft },
		};

		// Outline figure until the agent layer is live
		if ( !agent ) {
			Vector2D hs{ };
			preview_w2s( head, hs );
			list->AddCircleFilled( ImVec2( hs.x, hs.y ), 14.f, IM_COL32( 95, 100, 115, 70 ) );
			for ( const auto& [ a, b ] : skel_pairs ) {
				Vector2D sa{ }, sb{ };
				preview_w2s( a, sa );
				preview_w2s( b, sb );
				list->AddLine( ImVec2( sa.x, sa.y ), ImVec2( sb.x, sb.y ), IM_COL32( 95, 100, 115, 70 ), 8.f );
			}
		}

		n_esp::esp_player_t player;
		player.alpha          = 1.f;
		player.name           = "botox";
		player.bot            = false;
		player.health         = std::clamp( GET_VARIABLE( g_variables.m_vp_items_preview_health, int ), 0, 100 );
		player.health_factor  = static_cast< float >( player.health ) / 100.f;
		player.distance       = 420.f;
		player.weapon_def_idx = agent ? 40 : 7; // agent holds the ssg 08, outline = ak-47
		player.ammo_factor    = static_cast< float >( std::clamp( GET_VARIABLE( g_variables.m_vp_items_preview_ammo, int ), 0, ( std::max )( 1, GET_VARIABLE( g_variables.m_vp_items_preview_max_ammo, int ) ) ) ) /
		                        static_cast< float >( ( std::max )( 1, GET_VARIABLE( g_variables.m_vp_items_preview_max_ammo, int ) ) );
		player.money          = 4200;
		std::fill_n( player.flags, static_cast< int >( player_flags_max ), true ); // preview shows every flag picked in the menu

		player.box.left   = cx - box_w * 0.5f;
		player.box.top    = cy - box_h * 0.5f;
		player.box.right  = cx + box_w * 0.5f;
		player.box.bottom = cy + box_h * 0.5f;
		player.box.width  = box_w;
		player.box.height = box_h;

		player.has_obb  = true;
		player.obb_mins = agent ? Vector3D( -box_w * 0.5f / 2.9f, -16.f, joint( 0.f, 1.f, { } ).z ) : Vector3D( -16.f, -16.f, 0.f );
		player.obb_maxs = agent ? Vector3D( box_w * 0.5f / 2.9f, 16.f, joint( 0.f, 0.f, { } ).z ) : Vector3D( 16.f, 16.f, 72.f );
		player.frame.data[ 0 ][ 0 ] = 1.f;
		player.frame.data[ 1 ][ 1 ] = 1.f;
		player.frame.data[ 2 ][ 2 ] = 1.f;

		int idx = 0;
		for ( const auto& [ a, b ] : skel_pairs ) {
			player.skeleton_edges.push_back( { idx, idx + 1, a, b } );
			idx += 2;
		}
		player.has_los   = true;
		player.los_start = head;
		player.los_end   = Vector3D( head.x, head.y + 36.f, head.z );

		if ( bones ) {
			// botox csgo: standing hull through the agent frame, 2d box = its projected corners
			const Vector3D mins( -16.f, -16.f, 0.f ), maxs( 16.f, 16.f, 72.f );
			const auto& m = live.frame.data;
			float l = FLT_MAX, t = FLT_MAX, r = -FLT_MAX, b = -FLT_MAX;
			bool projected = true;
			for ( int i = 0; i < 8 && projected; i++ ) {
				const Vector3D p( ( i & 1 ) ? maxs.x : mins.x, ( i & 2 ) ? maxs.y : mins.y, ( i & 4 ) ? maxs.z : mins.z );
				const Vector3D w( m[ 0 ][ 0 ] * p.x + m[ 0 ][ 1 ] * p.y + m[ 0 ][ 2 ] * p.z + m[ 0 ][ 3 ],
				                  m[ 1 ][ 0 ] * p.x + m[ 1 ][ 1 ] * p.y + m[ 1 ][ 2 ] * p.z + m[ 1 ][ 3 ],
				                  m[ 2 ][ 0 ] * p.x + m[ 2 ][ 1 ] * p.y + m[ 2 ][ 2 ] * p.z + m[ 2 ][ 3 ] );
				Vector2D s{ };
				projected = live_w2s( w, s );
				l = ImMin( l, s.x ), t = ImMin( t, s.y ), r = ImMax( r, s.x ), b = ImMax( b, s.y );
			}
			if ( projected ) {
				player.box.left   = l;
				player.box.top    = t;
				player.box.right  = r;
				player.box.bottom = b;
				player.box.width  = r - l;
				player.box.height = b - t;
			}
			player.obb_mins       = mins;
			player.obb_maxs       = maxs;
			player.frame          = live.frame;
			player.skeleton_edges = live.edges;
			player.los_start      = live.head;
			player.los_end        = live.head + live.forward * 36.f;
		}

		// Visible pass (left of split)
		player.visible = true;
		std::vector< n_esp::esp_draw_cmd_t > vis_cmds;
		n_esp::draw_preview_extras( player, bones ? &live : nullptr, preview_w2s, vis_cmds );
		n_esp::draw_player( player, preview_w2s, vis_cmds );
		list->PushClipRect( body, ImVec2( split_x, body_end.y ), true );
		n_esp::render_commands( list, vis_cmds );
		list->PopClipRect( );

		// Occluded pass (right of split)
		if ( s_split < 0.99f ) {
			player.visible = false;
			std::vector< n_esp::esp_draw_cmd_t > invis_cmds;
			n_esp::draw_preview_extras( player, bones ? &live : nullptr, preview_w2s, invis_cmds );
			n_esp::draw_player( player, preview_w2s, invis_cmds );
			list->PushClipRect( ImVec2( split_x, body.y ), body_end, true );
			n_esp::render_commands( list, invis_cmds );
			list->PopClipRect( );
		}

		// Split divider & grab handle
		list->AddLine( ImVec2( split_x, body.y ), ImVec2( split_x, body_end.y ), ImGui::GetColorU32( ImGuiCol_Accent, 0.7f ), 1.f );
		list->AddCircleFilled( ImVec2( split_x, cy ), 4.f, ImGui::GetColorU32( ImGuiCol_Accent ) );

		list->AddRect( body, body_end, ImGui::GetColorU32( ImGuiCol_MenuOutline ), rounding );
		list->AddRect( pos, end, ImGui::GetColorU32( ImGuiCol_MenuWindowOutline ), style.WindowRounding );
		ImGui::PopClipRect( );
	}
	ImGui::End( );
	return size.x;
}
