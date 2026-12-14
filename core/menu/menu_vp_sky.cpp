#include "menu_internal.h"
#include "menu_esp_materials.h"
#include "../features/world/vp_sky.h"

#include <cmath>
#include <numbers>

/* visual port 12-14 unit sky ( amphs menu.world.cpp custom skies popup, sky chams ) */
namespace
{
	template< class T >
	T& var( const std::uint32_t id )
	{
		return GET_VARIABLE( id, T );
	}

	bool slider( const char* label, const std::uint32_t id, const float lo, const float hi, const char* format )
	{
		return ImGui::SliderFloat( label, &var< float >( id ), lo, hi, format, ImGuiSliderFlags_AlwaysClamp );
	}

	void color( const char* label, const std::uint32_t id ) { ImGui::ColorEdit4( label, &var< c_color >( id ), color_picker_no_alpha_flags ); }

	ImU32 rgba( const c_color& c, const int alpha ) { return IM_COL32( c[ 0 ], c[ 1 ], c[ 2 ], alpha ); }

	/* amphs draw_sun_dome: top view, centre = zenith, edge = horizon ( outer ring to -10 deg ), angle = direction ( 0 up = map +X, turns like the
	   game yaw ). drag moves the orb ( and switches to custom ), double click = default. match map light shows the map sun */
	void sun_dome( )
	{
		constexpr float pi = std::numbers::pi_v< float >;
		float& height_var  = var< float >( g_variables.m_vp_sky_orb_height );
		float& dir_var     = var< float >( g_variables.m_vp_sky_orb_direction );
		int& position      = var< int >( g_variables.m_vp_sky_orb_position );

		const float w      = ImGui::GetRowFrameWidth( );
		const ImVec2 r_min = ImVec2( ImGui::GetRowFrameLeft( ), ImGui::GetCursorScreenPos( ).y );
		ImGui::InvisibleButton( "##vp sky sun dome", ImVec2( w, 176.f ) );
		if ( ImGui::IsItemVisible( ) == false )
			return;

		const float cx = std::floor( r_min.x + w * 0.5f ), cy = std::floor( r_min.y + 86.f );
		const float R = 72.f, outer = R * ( 100.f / 90.f );

		float height = height_var, dir = dir_var;
		bool from_map = false;
		if ( position == 0 ) {
			float md[ 3 ]{ };
			if ( n_vp_sky::map_sun_dir( md ) ) {
				height   = std::asin( std::clamp( md[ 2 ], -1.f, 1.f ) ) * 180.f / pi;
				dir      = std::atan2( md[ 1 ], md[ 0 ] ) * 180.f / pi;
				from_map = true;
			}
		}

		const ImVec2 mouse = ImGui::GetMousePos( );
		const float mdx = mouse.x - cx, mdy = mouse.y - cy;
		const bool inside  = mdx * mdx + mdy * mdy <= ( outer + 10.f ) * ( outer + 10.f );
		const bool hovered = ImGui::IsItemHovered( ) && inside;
		static bool s_drag = false;
		if ( ImGui::IsItemActivated( ) && inside )
			s_drag = true;
		if ( !ImGui::IsItemActive( ) || !ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
			s_drag = false;
		const bool active = s_drag;
		if ( hovered && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) ) {
			height_var = 35.f;
			dir_var    = 120.f;
		} else if ( active && ImGui::IsMouseDown( ImGuiMouseButton_Left ) ) {
			const float dist = std::sqrt( mdx * mdx + mdy * mdy );
			float az         = std::atan2( -mdx, -mdy ) * 180.f / pi;
			if ( az < 0.f )
				az += 360.f;
			dir_var    = std::round( az );
			height_var = std::round( std::clamp( 90.f - dist / R * 90.f, -10.f, 90.f ) );
			position   = 1;
			height     = height_var;
			dir        = dir_var;
			from_map   = false;
		}

		ImDrawList* const dl = ImGui::GetWindowDrawList( );
		const c_color low = var< c_color >( g_variables.m_vp_sky_bottom ), high = var< c_color >( g_variables.m_vp_sky_top );
		const auto lerp_col = [ & ]( const float t ) {
			const auto mix = [ t ]( const int x, const int y ) { return static_cast< int >( x + ( y - x ) * t ); };
			return IM_COL32( mix( low[ 0 ], high[ 0 ] ), mix( low[ 1 ], high[ 1 ] ), mix( low[ 2 ], high[ 2 ] ), 255 );
		};
		dl->AddCircleFilled( ImVec2( cx, cy ), outer, IM_COL32( 14, 15, 19, 255 ), 64 );
		for ( int k = 0; k < 8; ++k ) {
			const float t = k / 7.f;
			dl->AddCircleFilled( ImVec2( cx, cy ), R * ( 1.f - t * 0.95f ), lerp_col( std::pow( t, 0.7f ) ), 64 );
		}
		const ImU32 guide = IM_COL32( 255, 255, 255, 34 );
		dl->AddCircle( ImVec2( cx, cy ), R * ( 60.f / 90.f ), guide, 64 );
		dl->AddCircle( ImVec2( cx, cy ), R * ( 30.f / 90.f ), guide, 64 );
		dl->AddLine( ImVec2( cx - R, cy ), ImVec2( cx + R, cy ), guide );
		dl->AddLine( ImVec2( cx, cy - R ), ImVec2( cx, cy + R ), guide );
		dl->AddCircle( ImVec2( cx, cy ), R, active || hovered ? ImGui::GetColorU32( ImGuiCol_Accent ) : IM_COL32( 255, 255, 255, 90 ), 64, 1.f );
		dl->AddCircle( ImVec2( cx, cy ), outer, IM_COL32( 255, 255, 255, 25 ), 64 );

		const ImU32 dim = ImGui::GetColorU32( ImGuiCol_TextDisabled );
		constexpr const char* marks[]{ "0", "90", "180", "270" };
		for ( int k = 0; k < 4; ++k ) {
			const float a     = k * 0.5f * pi;
			const ImVec2 size = ImGui::CalcTextSize( marks[ k ] );
			dl->AddText( ImVec2( std::floor( cx - std::sin( a ) * ( outer + 10.f ) - size.x * 0.5f ), std::floor( cy - std::cos( a ) * ( outer + 10.f ) - size.y * 0.5f ) ),
			             dim, marks[ k ] );
		}

		const float a   = dir * pi / 180.f;
		const float rad = R * ( 90.f - std::clamp( height, -10.f, 90.f ) ) / 90.f;
		const float sx = cx - std::sin( a ) * rad, sy = cy - std::cos( a ) * rad;
		const c_color sun = var< c_color >( g_variables.m_vp_sky_sun_color );
		dl->AddLine( ImVec2( cx, cy ), ImVec2( sx, sy ), rgba( sun, 70 ) );
		dl->AddCircleFilled( ImVec2( sx, sy ), 13.f, rgba( sun, 28 ), 24 );
		dl->AddCircleFilled( ImVec2( sx, sy ), 9.f, rgba( sun, 60 ), 24 );
		dl->AddCircleFilled( ImVec2( sx, sy ), 5.5f, rgba( sun, 255 ), 16 );
		dl->AddCircle( ImVec2( sx, sy ), 5.5f, IM_COL32( 0, 0, 0, 120 ), 16 );

		char info[ 64 ];
		if ( from_map )
			std::snprintf( info, sizeof( info ), "map sun   %.0f deg up   %.0f deg", height, dir < 0.f ? dir + 360.f : dir );
		else
			std::snprintf( info, sizeof( info ), "%.0f deg up   %.0f deg", height, dir );
		const ImVec2 info_size = ImGui::CalcTextSize( info );
		dl->AddText( ImVec2( std::floor( cx - info_size.x * 0.5f ), std::floor( r_min.y + 176.f - info_size.y ) ), active ? ImGui::GetColorU32( ImGuiCol_Accent ) : dim, info );
		if ( hovered && !active )
			dl->AddText( ImVec2( std::floor( r_min.x + 2.f ), std::floor( r_min.y + 2.f ) ), dim, "drag the sun" );
	}

	void live_popup( )
	{
		static int tab = 0;
		ImGui::Combo( "layer##vp sky", &tab, "sky\0clouds\0sun\0storm\0aurora\0stars\0" );

		switch ( tab ) {
		case 0:
			color( "zenith color##vp sky", g_variables.m_vp_sky_top );
			color( "horizon color##vp sky", g_variables.m_vp_sky_bottom );
			slider( "intensity##vp sky", g_variables.m_vp_sky_intensity, 0.f, 16.f, "%.2fx" );
			ImGui::TextDisabled( "base: gradient (shader sky off)" );
			break;
		case 1:
			color( "cloud color##vp sky", g_variables.m_vp_sky_cloud_color );
			ImGui::Checkbox( "cloud layer##vp sky", &var< bool >( g_variables.m_vp_sky_clouds ) );
			ImGui::Combo( "style##vp sky cloud", &var< int >( g_variables.m_vp_sky_cloud_style ), "puffy\0wispy\0layered\0" );
			slider( "amount##vp sky cloud", g_variables.m_vp_sky_cloud_cover, 0.f, 1.f, "%.2f" );
			slider( "size##vp sky cloud", g_variables.m_vp_sky_cloud_size, 0.25f, 4.f, "%.2fx" );
			slider( "opacity##vp sky cloud", g_variables.m_vp_sky_cloud_opacity, 0.f, 1.f, "%.2f" );
			slider( "softness##vp sky cloud", g_variables.m_vp_sky_cloud_softness, 0.f, 1.f, "%.2f" );
			slider( "brightness##vp sky cloud", g_variables.m_vp_sky_cloud_brightness, 0.f, 3.f, "%.2fx" );
			slider( "horizon fade##vp sky cloud", g_variables.m_vp_sky_cloud_horizon, 0.f, 1.f, "%.2f" );
			ImGui::Label( "wind" );
			slider( "speed##vp sky cloud", g_variables.m_vp_sky_cloud_speed, 0.f, 5.f, "%.2fx" );
			slider( "direction##vp sky cloud", g_variables.m_vp_sky_cloud_drift, 0.f, 360.f, "%.0f deg" );
			break;
		case 2:
			color( "sun color##vp sky", g_variables.m_vp_sky_sun_color );
			ImGui::Checkbox( "sky orb##vp sky", &var< bool >( g_variables.m_vp_sky_orb ) );
			ImGui::Combo( "style##vp sky orb", &var< int >( g_variables.m_vp_sky_orb_style ), "sun\0moon\0ringed planet\0" );
			if ( var< int >( g_variables.m_vp_sky_orb_style ) == 1 )
				slider( "moon phase##vp sky", g_variables.m_vp_sky_orb_phase, 0.f, 1.f, "%.2f" );
			slider( "size##vp sky orb", g_variables.m_vp_sky_orb_size, 0.2f, 6.f, "%.2fx" );
			slider( "glow##vp sky orb", g_variables.m_vp_sky_orb_glow, 0.f, 2.f, "%.2f" );
			slider( "brightness##vp sky orb", g_variables.m_vp_sky_orb_brightness, 0.f, 20.f, "%.1f" );
			ImGui::Combo( "position##vp sky orb", &var< int >( g_variables.m_vp_sky_orb_position ), "match map light\0custom\0" );
			sun_dome( );
			if ( var< int >( g_variables.m_vp_sky_orb_position ) == 1 ) {
				slider( "height##vp sky orb", g_variables.m_vp_sky_orb_height, -10.f, 90.f, "%.0f deg" );
				slider( "direction##vp sky orb", g_variables.m_vp_sky_orb_direction, 0.f, 360.f, "%.0f deg" );
				ImGui::Checkbox( "move shadows too##vp sky", &var< bool >( g_variables.m_vp_sky_orb_shadows ) );
			} else
				ImGui::TextDisabled( "sits where the map's real sun is (shadows match)" );
			break;
		case 3:
			ImGui::Checkbox( "storm clouds##vp sky", &var< bool >( g_variables.m_vp_sky_storm ) );
			ImGui::Checkbox( "lightning bolts##vp sky", &var< bool >( g_variables.m_vp_sky_storm_bolts ) );
			slider( "darkness##vp sky storm", g_variables.m_vp_sky_storm_darkness, 0.f, 1.f, "%.2f" );
			slider( "flashes##vp sky storm", g_variables.m_vp_sky_storm_flashes, 0.f, 3.f, "%.2f/s" );
			slider( "flash power##vp sky storm", g_variables.m_vp_sky_storm_power, 0.f, 4.f, "%.2fx" );
			ImGui::Label( "atmosphere" );
			ImGui::Checkbox( "horizon glow##vp sky", &var< bool >( g_variables.m_vp_sky_horizon ) );
			color( "glow color##vp sky", g_variables.m_vp_sky_horizon_color );
			slider( "glow##vp sky horizon", g_variables.m_vp_sky_horizon_glow, 0.f, 3.f, "%.2f" );
			slider( "haze##vp sky horizon", g_variables.m_vp_sky_haze, 0.f, 1.f, "%.2f" );
			ImGui::Checkbox( "rainbow##vp sky", &var< bool >( g_variables.m_vp_sky_rainbow ) );
			slider( "strength##vp sky rainbow", g_variables.m_vp_sky_rainbow_strength, 0.f, 2.f, "%.2f" );
			break;
		case 4:
			ImGui::Checkbox( "sky aurora##vp sky", &var< bool >( g_variables.m_vp_sky_aurora ) );
			color( "low color##vp sky aurora", g_variables.m_vp_sky_aurora_low );
			color( "high color##vp sky aurora", g_variables.m_vp_sky_aurora_high );
			slider( "strength##vp sky aurora", g_variables.m_vp_sky_aurora_strength, 0.f, 4.f, "%.2fx" );
			slider( "speed##vp sky aurora", g_variables.m_vp_sky_aurora_speed, 0.f, 5.f, "%.2fx" );
			slider( "height##vp sky aurora", g_variables.m_vp_sky_aurora_height, 0.3f, 3.f, "%.2f" );
			slider( "wave##vp sky aurora", g_variables.m_vp_sky_aurora_wave, 0.f, 3.f, "%.2f" );
			break;
		default:
			ImGui::Checkbox( "shooting stars##vp sky", &var< bool >( g_variables.m_vp_sky_meteors ) );
			slider( "rate##vp sky meteor", g_variables.m_vp_sky_meteor_rate, 0.05f, 4.f, "%.2f/s" );
			ImGui::Checkbox( "extra stars##vp sky", &var< bool >( g_variables.m_vp_sky_stars ) );
			slider( "amount##vp sky stars", g_variables.m_vp_sky_stars_amount, 0.f, 1.f, "%.2f" );
			break;
		}
	}
}

/* world group, after "skybox" */
void menu_vp_sky_live( )
{
	ImGui::Checkbox( "live sky", &var< bool >( g_variables.m_vp_sky_live ) );
	if ( var< bool >( g_variables.m_vp_sky_live ) )
		ImGui::OptionPopup( "live sky settings", [ & ]( ) { live_popup( ); }, ImVec2( 260.f, -1.f ) );
}

/* world group, after live sky */
void menu_vp_sky_chams( )
{
	ImGui::Checkbox( "sky chams", &var< bool >( g_variables.m_vp_sky_chams ) );
	if ( !var< bool >( g_variables.m_vp_sky_chams ) )
		return;
	ImGui::OptionPopup(
		"sky chams settings",
		[ & ]( ) {
			/* esp_ui::material_names without "original" ( the dome's own nuke material never shows ) */
			int& material = var< int >( g_variables.m_vp_sky_chams_material );
			material      = std::clamp( material, 1, IM_ARRAYSIZE( esp_ui::material_names ) - 1 );
			if ( ImGui::BeginCombo( "material##vp sky chams", esp_ui::material_names[ material ] ) ) {
				for ( int i = 1; i < IM_ARRAYSIZE( esp_ui::material_names ); ++i )
					if ( ImGui::Selectable( esp_ui::material_names[ i ], material == i ) )
						material = i;
				ImGui::EndCombo( );
			}
			ImGui::ColorEdit4( "color##vp sky chams", &var< c_color >( g_variables.m_vp_sky_chams_color ), color_picker_alpha_flags );
			slider( "size##vp sky chams", g_variables.m_vp_sky_chams_size, 1000.f, 30000.f, "%.0f u" );
			slider( "height##vp sky chams", g_variables.m_vp_sky_chams_height, -5000.f, 5000.f, "%.0f u" );
		},
		ImVec2( 220.f, -1.f ) );
}
