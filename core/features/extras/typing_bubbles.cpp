#include "net.h"

#include <algorithm>
#include <cmath>

namespace
{
	/* 3-dots-bounce.svg: 3 dots, begin 0.1 s apart, hop 6 px over 0.6 s ( one parabola ), loop 1.05 s */
	constexpr float k_period = 1.05f;

	float hop( const float t )
	{
		const float v = t / 0.3f - 1.f;
		return t >= 0.f && t <= 0.6f ? 6.f * ( 1.f - v * v ) : 0.f;
	}

	struct bubble_t {
		ImVec2 m_pos{ };
	};

	std::mutex s_mutex;
	std::vector< bubble_t > s_bubbles;
	float s_scale = 0.5f;
	ImU32 s_color = IM_COL32_WHITE;

	C_BaseEntity* pawn_of( C_BaseEntity* controller )
	{
		const std::uint32_t* handle = n_extras::field< std::uint32_t >( controller, "CBasePlayerController", "m_hPawn" );
		return handle && *handle != 0xFFFFFFFFu && EntitySystem::pEntitySystem ? EntitySystem::GetEntityByHandle( C_BaseHandle( *handle ) ) : nullptr;
	}
}

void n_extras_net::bubbles_paint( )
{
	std::vector< bubble_t > bubbles;

	const bool on = GET_VARIABLE( g_variables.m_typing_bubbles, bool ) && GET_VARIABLE( g_variables.m_botox_network, bool ) &&
	                !GET_VARIABLE( g_variables.m_safe_mode, bool ) && Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) &&
	                EntitySystem::pEntitySystem;

	if ( on ) {
		const auto* local = reinterpret_cast< C_BaseEntity* >( CCSPlayerController::GetLocalPlayer( ) );
		for ( int i = 1; i <= 64; i++ ) {
			C_BaseEntity* const controller = EntitySystem::GetEntityByIndex( i );
			if ( !controller || !controller->IsEntityPlayerController( ) )
				continue;
			if ( controller == local ? !local_typing( ) : !botox_net_typing( i ) )
				continue;

			C_BaseEntity* const pawn = pawn_of( controller );
			CGameSceneNode* const node = pawn ? pawn->GetSceneNode( ) : nullptr;
			if ( !node || pawn->GetHealth( ) <= 0 )
				continue;

			/* hull top 72 standing; above head */
			const Vector3D at = node->GetAbsOrigin( ) + Vector3D( 0.f, 0.f, 72.f + 8.f );
			Vector2D screen{ };
			if ( !Math::WorldToScreen( at, screen ) || ( controller != local && !n_extras::visible_from_eye( at ) ) )
				continue;
			bubbles.push_back( { ImVec2( screen.x, screen.y ) } );
		}
	}

	std::scoped_lock lock( s_mutex );
	s_bubbles = std::move( bubbles );
	s_scale   = std::clamp( GET_VARIABLE( g_variables.m_typing_bubbles_size, float ), 0.5f, 4.f ) * 0.5f;
	s_color   = GET_VARIABLE( g_variables.m_typing_bubbles_color, c_color ).get_u32( );
}

void n_extras_net::bubbles_render( ImDrawList* list )
{
	if ( !list )
		return;
	std::scoped_lock lock( s_mutex );
	if ( s_bubbles.empty( ) )
		return;

	/* Math::WorldToScreen = logical DisplaySize, background list = screen px */
	const ImVec2 display = ImGui::GetIO( ).DisplaySize;
	const ImVec2 to_px( display.x > 0.f ? g_ctx.m_width / display.x : 1.f, display.y > 0.f ? g_ctx.m_height / display.y : 1.f );

	const float phase = static_cast< float >( std::fmod( n_extras::now( ), static_cast< double >( k_period ) ) );
	for ( const bubble_t& bubble : s_bubbles )
		for ( int dot = 0; dot < 3; dot++ ) {
			const float x = static_cast< float >( dot - 1 ) * 8.f * s_scale;
			const float y = hop( phase - 0.1f * static_cast< float >( dot ) ) * s_scale;
			list->AddCircleFilled( ImVec2( bubble.m_pos.x * to_px.x + x, bubble.m_pos.y * to_px.y - y ), 3.f * s_scale, s_color, 12 );
		}
}

void n_extras_net::bubbles_reset( )
{
	std::scoped_lock lock( s_mutex );
	s_bubbles.clear( );
}
