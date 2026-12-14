#pragma once
#include "menu_internal.h"
#include "../features/esp/esp.h"
#include "../features/esp/inner_glow.h"
#include "../features/esp/preview_model.h"
#include "../features/esp/preview_projection.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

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
		static bool s_drag   = false;

		/* our own agent render ( preview_model.cpp ), 2x the card; the esp projects through the same camera */
		constexpr float k_supersample = 2.f;
		const unsigned int agent_w = static_cast< unsigned int >( body_size.x * k_supersample );
		const unsigned int agent_h = static_cast< unsigned int >( body_size.y * k_supersample );
		float camera[ 4 ][ 4 ], eye[ 3 ];
		n_preview_proj::menu_camera( body_size.x / body_size.y, camera, eye );
		const n_preview_model::pose_t pose = n_preview_model::pose_at( GetTickCount64( ) );
		ID3D11ShaderResourceView* views[ 3 ]{ };
		n_preview_model::render( agent_w, agent_h, pose, camera, eye, views );
		ID3D11ShaderResourceView* const agent = views[ 0 ];
		ID3D11ShaderResourceView* const twin  = views[ 1 ];
		ID3D11ShaderResourceView* const shape = views[ 2 ];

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

		const float cx = body.x + body_size.x * 0.5f;
		const float cy = body.y + body_size.y * 0.5f;

		const ImVec2 img_min = body, img_size = body_size, img_max = body_end;

		if ( agent ) {
			list->PushClipRect( body, ImVec2( split_x, body_end.y ), true );
			n_esp::draw_preview_glow( list, shape, img_min, img_max, true );
			list->AddCallback( n_preview_model::premultiplied_blend, nullptr );
			list->AddImage( static_cast< ImTextureID >( agent ), img_min, img_max );
			list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
			list->PopClipRect( );
		}

		/* right of the split = the same agent behind a wall */
		if ( s_split < 0.99f ) {
			list->AddRectFilled( ImVec2( split_x, body.y ), body_end, IM_COL32( 16, 18, 26, 220 ), rounding, ImDrawFlags_RoundCornersRight );
			if ( agent ) {
				list->PushClipRect( ImVec2( split_x, body.y ), body_end, true );
				/* twin may draw nothing ( occluded chams off ): outline from the visible agent, same pose + camera */
				n_esp::draw_preview_glow( list, shape, img_min, img_max, false );
				if ( twin ) {
					list->AddCallback( n_preview_model::premultiplied_blend, nullptr );
					list->AddImage( static_cast< ImTextureID >( twin ), img_min, img_max );
					list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
				}
				list->PopClipRect( );
			}
		}

		if ( auto* glow = n_inner_glow::preview_overlay( shape, agent_w, agent_h, ( split_x - img_min.x ) / img_size.x ) ) {
			list->PushClipRect( body, body_end, true );
			list->AddImage( static_cast< ImTextureID >( glow ), img_min, img_max );
			list->PopClipRect( );
		}

		/* same pose + camera the agent was drawn with: esp sits on the model */
		n_esp::preview_agent_t live{ };
		const bool bones = agent != nullptr;
		if ( bones ) {
			Vector3D joints[ n_preview_model::k_joints ];
			for ( int j = 0; j < n_preview_model::k_joints; ++j )
				joints[ j ] = Vector3D( pose.bones[ j ].pos[ 0 ], pose.bones[ j ].pos[ 1 ], pose.bones[ j ].pos[ 2 ] );
			n_esp::preview_snapshot( joints, live );
		}
		std::memcpy( live.view_proj, camera, sizeof( camera ) );
		live.cam_origin = Vector3D( eye[ 0 ], eye[ 1 ], eye[ 2 ] );
		const n_esp::w2s_fn preview_w2s = [ & ]( const Vector3D& world, Vector2D& screen ) -> bool {
			float u = 0.f, v = 0.f;
			if ( !n_preview_proj::to_uv( live.view_proj, world.x, world.y, world.z, u, v ) )
				return false;
			screen.x = img_min.x + u * img_size.x;
			screen.y = img_min.y + v * img_size.y;
			return true;
		};

		if ( !agent ) {
			const char* const text = "loading agent";
			const ImVec2 text_size = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, text );
			list->AddText( font, font->FontSize, ImVec2( cx - text_size.x * 0.5f, cy - text_size.y * 0.5f ), ImGui::GetColorU32( ImGuiCol_TextDisabled ), text );
		}

		if ( bones ) {
			n_esp::esp_player_t player;
			player.alpha          = 1.f;
			player.name           = "botox";
			player.bot            = false;
			player.health         = std::clamp( GET_VARIABLE( g_variables.m_vp_items_preview_health, int ), 0, 100 );
			player.health_factor  = static_cast< float >( player.health ) / 100.f;
			player.distance       = 420.f;
			player.weapon_def_idx = 7; // agent holds the ak-47
			const int max_ammo    = ( std::max )( 1, GET_VARIABLE( g_variables.m_vp_items_preview_max_ammo, int ) );
			player.ammo_factor    = static_cast< float >( std::clamp( GET_VARIABLE( g_variables.m_vp_items_preview_ammo, int ), 0, max_ammo ) ) / static_cast< float >( max_ammo );
			player.money          = 4200;
			std::fill_n( player.flags, static_cast< int >( player_flags_max ), true ); // preview shows every flag picked in the menu

			/* botox csgo: standing hull through the agent frame, 2d box = its projected corners */
			player.has_obb  = true;
			player.obb_mins = Vector3D( -16.f, -16.f, 0.f );
			player.obb_maxs = Vector3D( 16.f, 16.f, 72.f );
			player.frame    = live.frame;
			const auto& m   = live.frame.data;
			float l = FLT_MAX, t = FLT_MAX, r = -FLT_MAX, b = -FLT_MAX;
			bool projected = true;
			for ( int i = 0; i < 8 && projected; i++ ) {
				const Vector3D p( ( i & 1 ) ? player.obb_maxs.x : player.obb_mins.x, ( i & 2 ) ? player.obb_maxs.y : player.obb_mins.y,
				                  ( i & 4 ) ? player.obb_maxs.z : player.obb_mins.z );
				const Vector3D w( m[ 0 ][ 0 ] * p.x + m[ 0 ][ 1 ] * p.y + m[ 0 ][ 2 ] * p.z + m[ 0 ][ 3 ],
				                  m[ 1 ][ 0 ] * p.x + m[ 1 ][ 1 ] * p.y + m[ 1 ][ 2 ] * p.z + m[ 1 ][ 3 ],
				                  m[ 2 ][ 0 ] * p.x + m[ 2 ][ 1 ] * p.y + m[ 2 ][ 2 ] * p.z + m[ 2 ][ 3 ] );
				Vector2D s{ };
				projected = preview_w2s( w, s );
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
			player.skeleton_edges = live.edges;
			player.has_los        = true;
			player.los_start      = live.head;
			player.los_end        = live.head + live.forward * 36.f;

			player.visible = true;
			std::vector< n_esp::esp_draw_cmd_t > vis_cmds;
			n_esp::draw_preview_extras( player, &live, preview_w2s, vis_cmds );
			n_esp::draw_player( player, preview_w2s, vis_cmds );
			list->PushClipRect( body, ImVec2( split_x, body_end.y ), true );
			n_esp::render_commands( list, vis_cmds );
			list->PopClipRect( );

			if ( s_split < 0.99f ) {
				player.visible = false;
				std::vector< n_esp::esp_draw_cmd_t > invis_cmds;
				n_esp::draw_preview_extras( player, &live, preview_w2s, invis_cmds );
				n_esp::draw_player( player, preview_w2s, invis_cmds );
				list->PushClipRect( ImVec2( split_x, body.y ), body_end, true );
				n_esp::render_commands( list, invis_cmds );
				list->PopClipRect( );
			}
		}

		list->AddLine( ImVec2( split_x, body.y ), ImVec2( split_x, body_end.y ), ImGui::GetColorU32( ImGuiCol_Accent, 0.7f ), 1.f );
		list->AddCircleFilled( ImVec2( split_x, cy ), 4.f, ImGui::GetColorU32( ImGuiCol_Accent ) );

		list->AddRect( body, body_end, ImGui::GetColorU32( ImGuiCol_MenuOutline ), rounding );
		list->AddRect( pos, end, ImGui::GetColorU32( ImGuiCol_MenuWindowOutline ), style.WindowRounding );
		ImGui::PopClipRect( );
	}
	ImGui::End( );
	return size.x;
}
