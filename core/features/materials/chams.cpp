#include "materials.h"
#include "chams_order.h"
#include "shot_ghost.h"
#include "../esp/inner_glow.h"
#include "../esp/sound_esp.h"
#include "../../config/variables.h"
#include "../world/vp_sky.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace n_vp_items
{
	int chams_group( int index );
	const std::vector< int >& chams_layers( int group, bool occluded );
	const std::vector< c_color >& chams_colors( int group, bool occluded );
}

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
		kind_item,           // vp_items dropped item groups
		kind_sky,            // vp_sky sky chams dome
		kind_max
	};

	/* menu id = 1 + style, 0 = original ( menu_esp_materials.h material_names order ) */
	enum e_chams_mat_style : int {
		mat_style_wireframe = 0,
		mat_style_liquid,
		mat_style_metallic,
		mat_style_matte,
		mat_style_flat,
		mat_style_bloom,
		mat_style_outlines,
		mat_style_glow,
		mat_style_electric,
		mat_style_distortion,
		mat_style_hologram,
		mat_style_pearl,
		/* botox tf2 fx_cham_ps looks redone as stock cs2 vmats */
		mat_style_shaded,
		mat_style_pearlescent,
		mat_style_ambient,
		mat_style_gold,
		mat_style_damascus,
		mat_style_crystal,
		mat_style_wet,
		mat_style_fresnel,
		mat_style_lava,
		mat_style_bubble,
		mat_style_neon,
		mat_style_network,
		mat_style_soap,
		mat_style_aurora,
		mat_style_aquarium,
		mat_style_sky,
		mat_style_grid,
		mat_style_latex,
		mat_style_xray,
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
	constexpr const char* k_style_names[ mat_style_max ]  = { "wire2", "liquid", "metallic", "matte", "flat", "bloom", "outlines", "glow", "electric", "distortion", "hologram", "pearl",
	                                                          "shaded", "pearlescent", "ambient", "gold", "damascus", "crystal", "wet", "fresnel", "lava",
	                                                          "bubble", "neon", "network", "soap", "aurora", "aquarium", "sky", "grid", "latex", "xray" };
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
		group_t m_sound;
		group_t m_shot;
		std::atomic< bool > m_shot_xqz{ true };
		group_t m_arms;
		group_t m_sleeve;
		group_t m_weapon;
		group_t m_item_vis[ 6 ];
		group_t m_item_invis[ 6 ];
		group_t m_sky;

		std::atomic< void** > m_mats[ variant_max ][ mat_style_max ]{ };
		std::atomic< void** > m_none{ nullptr };
		std::atomic< void** > m_core[ 2 ]{ }; // inner glow: [ visible ] = depth tested, [ 0 ] = xqz
		std::atomic< void** > m_mark[ 2 ]{ }; // inner glow marker ( n_inner_glow mask ), same index

		/* entity index + 1 | esp "only on sound" alpha << 16 | sound material alpha << 24, 0 = empty slot */
		std::atomic< std::uint32_t > m_enemies[ 64 ]{ };
		/* entity index + 1, 0 = empty slot */
		std::atomic< int > m_arms_index[ k_max_arms ]{ };
		std::atomic< int > m_weapon_index[ k_max_weapons ]{ };

		std::atomic< bool > m_has_xqz{ false };          // any occluded layer, enemies or items
		std::atomic< std::uint32_t > m_carried[ 1024 ]{ }; // bit per entity index: owned by an enemy ( guns, c4 )
		std::atomic< int > m_ordered{ 0 };

		/* esp internal glow: ( pawn index + 1 ) << 9 | visible << 8 | fade alpha, packed, 0 = end */
		std::atomic< bool > m_inner_on{ false };
		std::atomic< bool > m_inner_model{ true };
		std::atomic< int > m_inner[ 64 ]{ };
		std::atomic< std::uint32_t > m_inner_rgba[ 2 ]{ }; // [ visible ]
		std::atomic< float > m_inner_intensity{ 1.f };

		std::atomic< int > m_drawn[ kind_max ]{ };
	};

	shared_t g_chams{ };
	bool g_mats_created = false;

	/* textures all checked in pak01 12-06. velocity's primary_white_color_tga_21186c76 / default_normal_tga_7652cb are gone = error checker,
	   swapped for k_white / k_normal */
	constexpr char k_white[]  = "materials/default/default_mask_tga_fde710a5.vtex";
	constexpr char k_normal[] = "materials/default/default_normal_tga_f93ac262.vtex"; // dxt5nm ( normal in alpha + green ): generic.vfx only
	/* csgo_complex / csgo_character read the normal from red + green, roughness from blue: f93ac262 there = sideways normal, hard seams */
	constexpr char k_normal_gloss[] = "materials/default/default_normal_tga_4c6e7391.vtex"; // roughness 0.10
	constexpr char k_normal_satin[] = "materials/default/default_normal_tga_5cb77851.vtex"; // 0.50
	constexpr char k_normal_rough[] = "materials/default/default_normal_tga_f58a63c2.vtex"; // 1.00
	constexpr char k_mask[]   = "materials/default/default_mask_tga_344101f8.vtex";
	constexpr char k_waves[]  = "materials/dev/water_waves.vtex";
	constexpr char k_cracks[] = "materials/particle/electrical/electrical_cracks.vtex";

	constexpr char k_kv3_header[] =
		"<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n{\n";

	/* velocity systems/impl/materials.cpp, verbatim but textures */
	constexpr char k_kv_electric[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
		format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"

			F_SELF_ILLUM = 1
			F_RENDER_BACKFACES = 1
			F_TRANSLUCENT = 1

			g_vColorTint = [0.0, 0.0, 0.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 0.8

			g_flSelfIllumBrightness = 3.0
			g_flSelfIllumScale = 1.5
			g_vSelfIllumTint = [0.4, 0.7, 1.0]
			g_flSelfIllumAlbedoFactor = 0.3
			g_vSelfIllumScrollSpeed = [0.15, 0.1]

			g_vTexCoordScrollSpeed = [0.03, 0.02]
			g_vTexCoordScale = [2.0, 2.0]

			g_bFogEnabled = 0

			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tSelfIllumMask = resource:"materials/particle/electrical/electrical_cracks.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	constexpr char k_kv_liquid[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
			shader = "csgo_complex.vfx"

			F_SELF_ILLUM = 1
			F_RENDER_BACKFACES = 1
			F_TRANSLUCENT = 1

			g_vColorTint = [0.0, 0.0, 0.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 0.8

			g_flSelfIllumBrightness = 3.0
			g_flSelfIllumScale = 1.5
			g_vSelfIllumTint = [0.4, 0.7, 1.0]
			g_flSelfIllumAlbedoFactor = 0.3
			g_vSelfIllumScrollSpeed = [0.05, 0.03]

			g_vTexCoordScrollSpeed = [0.01, 0.005]

			g_bFogEnabled = 0

			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tSelfIllumMask = resource:"materials/dev/water_waves.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
            })#";

	constexpr char k_kv_liquid_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
		format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"

			F_SELF_ILLUM = 1
			F_RENDER_BACKFACES = 1
			F_TRANSLUCENT = 1
			F_DISABLE_Z_BUFFERING = 1

			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 0.8

			g_flSelfIllumBrightness = 3.0
			g_flSelfIllumScale = 1.5
			g_vSelfIllumTint = [0.4, 0.7, 1.0]
			g_flSelfIllumAlbedoFactor = 0.3
			g_vSelfIllumScrollSpeed = [0.05, 0.03]

			g_vTexCoordScrollSpeed = [0.01, 0.005]

			g_bFogEnabled = 0

			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tSelfIllumMask = resource:"materials/dev/water_waves.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	constexpr char k_kv_metallic[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_character.vfx"

                F_IRIDESCENCE = 1
                F_CLOTH_SHADING = 1
                F_RENDER_BACKFACES = 1
                F_DISABLE_Z_PREPASS = 1
                F_TRANSLUCENT = 1
                F_ADDITIVE_BLEND = 1

                g_vColorTint = [1.0, 1.0, 1.0]
                g_flModelTintAmount = 1.0
                g_flOpacityScale = 1.0

                g_vTexCoordScrollSpeed = [0.05, 0.02]
                g_vTexCoordScale = [1.2, 1.2]

                g_flIridescentStrength = 2.0
                g_flIridescentFresnelStrength = 15.0
                g_flIridescentHueShift = 0.5

                g_flSheenScale = 10.0
                g_flSheenTintColor = [1.0, 1.0, 1.0]

                g_fContrast = 0.5
                g_fBrightness = 1.5
                g_fSaturation = 1.5

                g_flAmbientOcclusionMasking = 0.0
                g_bFogEnabled = 0

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tNormal = resource:"materials/dev/water_waves.vtex"
                g_tMetalness = resource:"materials/dev/water_waves.vtex"
                g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tIridescentThickness_Mask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
            })#";

	constexpr char k_kv_matte[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "generic.vfx"

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tNormal = resource:"materials/default/default_normal_tga_f93ac262.vtex"
            })#";

	constexpr char k_kv_matte_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "generic.vfx"

                F_DISABLE_Z_BUFFERING = 1
                F_DISABLE_Z_WRITE = 1

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tNormal = resource:"materials/default/default_normal_tga_f93ac262.vtex"
            })#";

	constexpr char k_kv_flat[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_unlitgeneric.vfx"

                F_RENDER_BACKFACES = 0
                F_DISABLE_Z_BUFFERING = 0
                F_PAINT_VERTEX_COLORS = 1
                F_TRANSLUCENT = 1
                F_BLEND_MODE = 1

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tNormal = resource:"materials/default/default_normal_tga_f93ac262.vtex"
            })#";

	constexpr char k_kv_flat_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_unlitgeneric.vfx"

                F_RENDER_BACKFACES = 0
                F_DISABLE_Z_BUFFERING = 1
                F_DISABLE_Z_WRITE = 1
                F_PAINT_VERTEX_COLORS = 1
                F_TRANSLUCENT = 1
                F_BLEND_MODE = 1

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tNormal = resource:"materials/default/default_normal_tga_f93ac262.vtex"
            })#";

	constexpr char k_kv_bloom[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "solidcolor.vfx"

                F_DISABLE_Z_WRITE = 0

                g_vColorTint = [8.0, 8.0, 8.0]
            })#";

	constexpr char k_kv_bloom_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "solidcolor.vfx"

                F_IGNOREZ = 1
                F_DISABLE_Z_WRITE = 1

                g_vColorTint = [5.0, 5.0, 5.0]
            })#";

	constexpr char k_kv_outlines[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1

                g_vColorTint = [1.0, 1.0, 1.0, 0.0]
                g_flOpacityScale = 0.45
                g_flFresnelExponent = 0.75
                g_flFresnelFalloff = 1.0
                g_flFresnelMax = 0.0
                g_flFresnelMin = 1.0
			g_flColorBoost = 2.25
                g_flToolsVisCubemapReflectionRoughness = 1.0
                g_flBeginMixingRoughness = 1.0

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
            })#";

	constexpr char k_kv_outlines_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1
                F_DISABLE_Z_BUFFERING = 1
                F_DISABLE_Z_WRITE = 1

                g_vColorTint = [1.0, 1.0, 1.0, 0.0]
                g_flOpacityScale = 0.45
                g_flFresnelExponent = 0.75
                g_flFresnelFalloff = 1.0
                g_flFresnelMax = 0.0
                g_flFresnelMin = 1.0
			g_flColorBoost = 2.25
                g_flToolsVisCubemapReflectionRoughness = 1.0
                g_flBeginMixingRoughness = 1.0

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
            })#";

	constexpr char k_kv_glow[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1
                F_IGNOREZ = 0
                F_DISABLE_Z_BUFFERING = 0
                F_RENDER_BACKFACES = 0

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flFresnelExponent = 1.5
			g_flFresnelFalloff = 5.0
			g_flFresnelMax = 0.0
			g_flFresnelMin = 1.0
			g_flColorBoost = 20.0
			g_flOpacityScale = 0.6

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
            })#";

	constexpr char k_kv_glow_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1
                F_IGNOREZ = 1
                F_DISABLE_Z_BUFFERING = 1
                F_DISABLE_Z_WRITE = 1
                F_RENDER_BACKFACES = 0

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flFresnelExponent = 1.5
			g_flFresnelFalloff = 5.0
			g_flFresnelMax = 0.0
			g_flFresnelMin = 1.0
			g_flColorBoost = 20.0
			g_flOpacityScale = 0.6

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
            })#";

	/* inner glow core: glow mat with fresnel flipped ( Min = edge value, Max = centre ), bright where the body faces the camera,
	   fading out to the silhouette */
	constexpr char k_kv_core[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1
                F_IGNOREZ = 0
                F_DISABLE_Z_BUFFERING = 0
                F_RENDER_BACKFACES = 0

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flFresnelExponent = 1.0
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 1.0
			g_flFresnelMin = 0.0
			g_flColorBoost = 4.0
			g_flOpacityScale = 1.0

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
            })#";

	constexpr char k_kv_core_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
            format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
            {
                shader = "csgo_effects.vfx"

                F_ADDITIVE_BLEND = 1
                F_BLEND_MODE = 1
                F_TRANSLUCENT = 1
                F_IGNOREZ = 1
                F_DISABLE_Z_BUFFERING = 1
                F_DISABLE_Z_WRITE = 1
                F_RENDER_BACKFACES = 0

                g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flFresnelExponent = 1.0
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 1.0
			g_flFresnelMin = 0.0
			g_flColorBoost = 4.0
			g_flOpacityScale = 1.0

                g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
                g_tMask1 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
                g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
            })#";

	/* inner glow marker: draws nothing ( additive black ), only carries the 32x2 / 2x32 texture the d3d11 hook looks for */
	std::string build_mark_kv3( const char* texture, const bool occluded )
	{
		std::string kv = k_kv3_header;
		kv += "\tshader = \"csgo_effects.vfx\"\n";
		kv += "\tF_ADDITIVE_BLEND = 1\n\tF_BLEND_MODE = 1\n\tF_TRANSLUCENT = 1\n\tF_DISABLE_Z_WRITE = 1\n\tF_RENDER_BACKFACES = 0\n";
		kv += occluded ? "\tF_IGNOREZ = 1\n\tF_DISABLE_Z_BUFFERING = 1\n" : "\tF_IGNOREZ = 0\n\tF_DISABLE_Z_BUFFERING = 0\n";
		kv += "\tg_vColorTint = [0.0, 0.0, 0.0, 1.0]\n\tg_flColorBoost = 1.0\n\tg_flOpacityScale = 1.0\n";
		kv += std::string( "\tg_tColor = resource:\"" ) + texture + "\"\n";
		for ( const char* key : { "g_tMask1", "g_tMask2", "g_tMask3" } )
			kv += std::string( "\t" ) + key + " = resource:\"" + k_mask + "\"\n";
		return kv + "}\n";
	}

	constexpr char k_kv_hologram[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
		format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"

			F_SELF_ILLUM = 1
			F_RENDER_BACKFACES = 1
			F_TRANSLUCENT = 1

			g_vColorTint = [0.0, 0.0, 0.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 0.6

			g_flSelfIllumBrightness = 4.5
			g_flSelfIllumScale = 2.0
			g_vSelfIllumTint = [0.45, 0.85, 1.0]
			g_flSelfIllumAlbedoFactor = 0.55
			g_vSelfIllumScrollSpeed = [0.0, 0.35]

			g_vTexCoordScale = [0.75, 9.0]

			g_bFogEnabled = 0

			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tSelfIllumMask = resource:"materials/dev/water_waves.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	constexpr char k_kv_hologram_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
		format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"

			F_SELF_ILLUM = 1
			F_RENDER_BACKFACES = 1
			F_TRANSLUCENT = 1
			F_DISABLE_Z_BUFFERING = 1

			g_vColorTint = [0.0, 0.0, 0.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 0.6

			g_flSelfIllumBrightness = 4.5
			g_flSelfIllumScale = 2.0
			g_vSelfIllumTint = [0.45, 0.85, 1.0]
			g_flSelfIllumAlbedoFactor = 0.55
			g_vSelfIllumScrollSpeed = [0.0, 0.35]

			g_vTexCoordScale = [0.75, 9.0]

			g_bFogEnabled = 0

			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tSelfIllumMask = resource:"materials/dev/water_waves.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	constexpr char k_kv_distortion[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
		format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"

			F_ADDITIVE_BLEND = 1
			F_BLEND_MODE = 1
			F_TRANSLUCENT = 1
			F_RENDER_BACKFACES = 1

			g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flOpacityScale = 0.85
			g_flFresnelExponent = 1.25
			g_flFresnelFalloff = 2.25
			g_flFresnelMax = 0.32
			g_flFresnelMin = 1.0
			g_flColorBoost = 14.0
			g_vTexCoordScrollSpeed = [0.24, 0.17]
			g_vTexCoordScale = [2.75, 2.75]
			g_flToolsVisCubemapReflectionRoughness = 1.0
			g_flBeginMixingRoughness = 1.0

			g_tColor = resource:"materials/dev/water_waves.vtex"
			g_tMask1 = resource:"materials/dev/water_waves.vtex"
			g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	constexpr char k_kv_distortion_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
		format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"

			F_ADDITIVE_BLEND = 1
			F_BLEND_MODE = 1
			F_TRANSLUCENT = 1
			F_RENDER_BACKFACES = 1
			F_DISABLE_Z_BUFFERING = 1
			F_DISABLE_Z_WRITE = 1

			g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flOpacityScale = 0.85
			g_flFresnelExponent = 1.25
			g_flFresnelFalloff = 2.25
			g_flFresnelMax = 0.32
			g_flFresnelMin = 1.0
			g_flColorBoost = 14.0
			g_vTexCoordScrollSpeed = [0.24, 0.17]
			g_vTexCoordScale = [2.75, 2.75]
			g_flToolsVisCubemapReflectionRoughness = 1.0
			g_flBeginMixingRoughness = 1.0

			g_tColor = resource:"materials/dev/water_waves.vtex"
			g_tMask1 = resource:"materials/dev/water_waves.vtex"
			g_tMask2 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	constexpr char k_kv_pearl[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
		format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_character.vfx"

			F_IRIDESCENCE = 1
			F_CLOTH_SHADING = 1
			F_RENDER_BACKFACES = 1
			F_DISABLE_Z_PREPASS = 1

			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 1.0

			g_vTexCoordScale = [1.0, 1.0]

			g_flIridescentStrength = 3.5
			g_flIridescentFresnelStrength = 4.0
			g_flIridescentHueShift = 1.0

			g_flSheenScale = 6.0
			g_flSheenTintColor = [1.0, 1.0, 1.0]

			g_fContrast = 0.35
			g_fBrightness = 1.25
			g_fSaturation = 1.6

			g_flAmbientOcclusionMasking = 0.0
			g_bFogEnabled = 0

			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tIridescentThickness_Mask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* botox tf2 shader chams ( fx_cham_ps.hlsl ) on stock cs2 shaders, params checked in shaders_pc_dir.vpk *_features.vcs 12-06.
	   procedural noise / bind pose position -> game textures panned in uv. all textures in pak01 12-06 */
	constexpr char k_damascus[] = "materials/models/weapons/customization/paints/antiqued/damascus_psd_cf544394.vtex";
	constexpr char k_noise[]    = "materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex";
	constexpr char k_worley[]   = "materials/dev/noise/worley_perlin_z0000_tga_37c9ebc1.vtex";
	constexpr char k_fire[]     = "materials/effects/fire_cloud1_color_tga_d783e8ef.vtex";
	constexpr char k_caustics[] = "materials/de_nuke/hr_nuke/caustics/caustics_004_color_mks_25af7814.vtex";
	constexpr char k_clouds[]   = "materials/effects/clouds_001_mask_psd_a537be2a.vtex";
	constexpr char k_grid[]     = "materials/dev/gray_grid_8_color_tga_2bcb1c0a.vtex";
	constexpr char k_marble[]   = "materials/models/weapons/customization/paints/hydrographic/marbleized_psd_29845fe0.vtex";
	constexpr char k_spectrum[] = "items/assets/paintkits/set_realism_camo/gsch_sport_color_ramp_psd_f9b8d84e.vtex";

	/* tf2 shaded: lit by the map instead of the camera key */
	constexpr char k_kv_shaded[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flMetalness = 0.0
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_5cb77851.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* tf2 pearlescent: white, soft view angle hue sheen */
	constexpr char k_kv_pearlescent[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_character.vfx"
			F_IRIDESCENCE = 1
			F_DISABLE_Z_PREPASS = 1
			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 1.0
			g_flIridescentStrength = 1.2
			g_flIridescentFresnelStrength = 2.0
			g_flIridescentHueShift = 0.55
			g_flAmbientOcclusionMasking = 0.0
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tIridescentThickness_Mask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* tf2 ambient ( debugambientcube ): soft wrapped light, no spec */
	constexpr char k_kv_ambient[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_character.vfx"
			F_CLOTH_SHADING = 1
			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 1.0
			g_flReflectance = 0.0
			g_flSheenScale = 1.0
			g_flSheenTintColor = [1.0, 1.0, 1.0]
			g_flAmbientOcclusionMasking = 0.0
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_f58a63c2.vtex"
			g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* tf2 gold: $color2 [.2 .11 .02] + envmap [.55 .3 .05] -> full metal, gold albedo */
	constexpr char k_kv_gold[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			g_vColorTint = [1.0, 0.66, 0.18]
			g_flModelTintAmount = 1.0
			g_flMetalness = 1.0
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* tf2 damascus: textured + phong. tf2 used ice_player, cs2 has the real damascus paint */
	constexpr char k_kv_damascus[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flMetalness = 0.6
			g_vTexCoordScale = [1.5, 1.5]
			g_bFogEnabled = 0
			g_tColor = resource:"materials/models/weapons/customization/paints/antiqued/damascus_psd_cf544394.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* tf2 crystal: see through, cold reflections */
	constexpr char k_kv_crystal[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			F_TRANSLUCENT = 1
			g_vColorTint = [0.85, 0.92, 1.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 0.4
			g_flMetalness = 1.0
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* tf2 wet: additive reflections only, a coat over the layer below */
	constexpr char k_kv_wet[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			F_TRANSLUCENT = 1
			F_ADDITIVE_BLEND = 1
			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 1.0
			g_flMetalness = 1.0
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* atlas fresnel: 5.5 * ( 1 - facing^0.75 ), blended not added ( glow = the additive one ) */
	constexpr char k_kv_fresnel[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"
			g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flFresnelExponent = 0.75
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 0.0
			g_flFresnelMin = 1.0
			g_flColorBoost = 5.5
			g_flOpacityScale = 1.0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* atlas lava: noise flowing up + hot spots glowing */
	constexpr char k_kv_lava[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			F_SELF_ILLUM = 1
			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flMetalness = 0.0
			g_vTexCoordScale = [1.5, 1.5]
			g_vTexCoordScrollSpeed = [0.0, 0.06]
			g_flSelfIllumBrightness = 3.0
			g_flSelfIllumScale = 1.5
			g_vSelfIllumTint = [1.0, 0.55, 0.1]
			g_flSelfIllumAlbedoFactor = 0.5
			g_vSelfIllumScrollSpeed = [0.0, 0.1]
			g_bFogEnabled = 0
			g_tColor = resource:"materials/effects/fire_cloud1_color_tga_d783e8ef.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_5cb77851.vtex"
			g_tSelfIllumMask = resource:"materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* atlas bubble: view angle colour ramp, added */
	constexpr char k_kv_bubble[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_character.vfx"
			F_IRIDESCENCE = 1
			F_TRANSLUCENT = 1
			F_ADDITIVE_BLEND = 1
			F_DISABLE_Z_PREPASS = 1
			g_vColorTint = [1.0, 1.0, 1.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 1.0
			g_flIridescentStrength = 6.0
			g_flIridescentFresnelStrength = 1.0
			g_flIridescentHueShift = 0.15
			g_flAmbientOcclusionMasking = 0.0
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tIridescentThickness_Mask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* atlas lsd ( botox neon ): rainbow bands sliding over the rim. colour texture alpha scales the whole pass: sticker spectrums have 0 */
	constexpr char k_kv_neon[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"
			F_ADDITIVE_BLEND = 1
			g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_vTexCoordScrollSpeed = [0.0, 0.2]
			g_flFresnelExponent = 3.0
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 0.0
			g_flFresnelMin = 1.0
			g_flColorBoost = 4.0
			g_flOpacityScale = 1.0
			g_tColor = resource:"items/assets/paintkits/set_realism_camo/gsch_sport_color_ramp_psd_f9b8d84e.vtex"
			g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* atlas network: drifting cells, two worley layers panning against each other */
	constexpr char k_kv_network[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"
			F_ADDITIVE_BLEND = 1
			g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flFresnelExponent = 1.0
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 1.0
			g_flFresnelMin = 1.0
			g_flColorBoost = 3.0
			g_flOpacityScale = 0.9
			g_vMask1Scale = [2.0, 2.0]
			g_vMask1PanSpeed = [0.03, 0.05]
			g_vMask2Scale = [3.1, 3.1]
			g_vMask2PanSpeed = [-0.04, 0.02]
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask1 = resource:"materials/dev/noise/worley_perlin_z0000_tga_37c9ebc1.vtex"
			g_tMask2 = resource:"materials/dev/noise/worley_perlin_z0000_tga_37c9ebc1.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* atlas soap: thin film swirls, film thickness = marbled paint */
	constexpr char k_kv_soap[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_character.vfx"
			F_IRIDESCENCE = 1
			F_TRANSLUCENT = 1
			F_DISABLE_Z_PREPASS = 1
			g_vColorTint = [0.85, 0.92, 1.0]
			g_flModelTintAmount = 1.0
			g_flOpacityScale = 0.6
			g_vTexCoordScrollSpeed = [0.02, 0.015]
			g_flIridescentStrength = 4.0
			g_flIridescentFresnelStrength = 2.5
			g_flIridescentHueShift = 0.0
			g_flAmbientOcclusionMasking = 0.0
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tIridescentThickness_Mask = resource:"materials/models/weapons/customization/paints/hydrographic/marbleized_psd_29845fe0.vtex"
		})#";

	/* atlas aurora: deep blue body, green streaks drifting up */
	constexpr char k_kv_aurora[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			F_SELF_ILLUM = 1
			g_vColorTint = [0.05, 0.35, 0.75]
			g_flModelTintAmount = 1.0
			g_flMetalness = 0.0
			g_vTexCoordScale = [0.6, 2.5]
			g_flSelfIllumBrightness = 3.0
			g_flSelfIllumScale = 1.5
			g_vSelfIllumTint = [0.35, 1.0, 0.55]
			g_flSelfIllumAlbedoFactor = 0.0
			g_vSelfIllumScrollSpeed = [0.0, 0.12]
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_5cb77851.vtex"
			g_tSelfIllumMask = resource:"materials/effects/clouds_001_mask_psd_a537be2a.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* atlas aquarium: blue body, caustics glowing over it */
	constexpr char k_kv_aquarium[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			F_SELF_ILLUM = 1
			g_vColorTint = [0.05, 0.45, 1.0]
			g_flModelTintAmount = 1.0
			g_flMetalness = 0.0
			g_vTexCoordScale = [2.0, 2.0]
			g_flSelfIllumBrightness = 3.0
			g_flSelfIllumScale = 1.5
			g_vSelfIllumTint = [0.44, 0.68, 0.8]
			g_flSelfIllumAlbedoFactor = 0.0
			g_vSelfIllumScrollSpeed = [0.04, 0.03]
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_5cb77851.vtex"
			g_tSelfIllumMask = resource:"materials/de_nuke/hr_nuke/caustics/caustics_004_color_mks_25af7814.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* atlas sky: blue body, clouds sliding sideways ( no grass band: no bind pose height in a vmat ) */
	constexpr char k_kv_sky[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_complex.vfx"
			F_SELF_ILLUM = 1
			g_vColorTint = [0.45, 0.78, 1.0]
			g_flModelTintAmount = 1.0
			g_flMetalness = 0.0
			g_vTexCoordScale = [1.2, 1.2]
			g_flSelfIllumBrightness = 1.2
			g_flSelfIllumScale = 1.0
			g_vSelfIllumTint = [1.0, 1.0, 1.0]
			g_flSelfIllumAlbedoFactor = 0.0
			g_vSelfIllumScrollSpeed = [0.06, 0.0]
			g_bFogEnabled = 0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_5cb77851.vtex"
			g_tSelfIllumMask = resource:"materials/effects/clouds_001_mask_psd_a537be2a.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tTintMask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
		})#";

	/* botox grid: dev grid cubed ( same mask x3 ) = lines pop, fill fades */
	constexpr char k_kv_grid[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"
			F_ADDITIVE_BLEND = 1
			g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_flFresnelExponent = 1.0
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 1.0
			g_flFresnelMin = 1.0
			g_flColorBoost = 2.0
			g_flOpacityScale = 1.0
			g_vMask1Scale = [4.0, 4.0]
			g_vMask2Scale = [4.0, 4.0]
			g_vMask3Scale = [4.0, 4.0]
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask1 = resource:"materials/dev/gray_grid_8_color_tga_2bcb1c0a.vtex"
			g_tMask2 = resource:"materials/dev/gray_grid_8_color_tga_2bcb1c0a.vtex"
			g_tMask3 = resource:"materials/dev/gray_grid_8_color_tga_2bcb1c0a.vtex"
		})#";

	/* murky latex / xray. both carry their own z flags: build_kv3's xqz insert would duplicate F_DISABLE_Z_WRITE */
	constexpr char k_kv_latex[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_character.vfx"
			F_DISABLE_Z_PREPASS = 1
			F_DISABLE_Z_WRITE = 1
			F_BLEND_MODE = 1
			F_RENDER_BACKFACES = 0
			g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_bFogEnabled = 0
			g_flMetalness = 0.000
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
		})#";

	constexpr char k_kv_latex_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_character.vfx"
			F_DISABLE_Z_BUFFERING = 1
			F_DISABLE_Z_PREPASS = 1
			F_DISABLE_Z_WRITE = 1
			F_BLEND_MODE = 1
			F_RENDER_BACKFACES = 0
			g_vColorTint = [1.0, 1.0, 1.0, 1.0]
			g_bFogEnabled = 0
			g_flMetalness = 0.000
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tAmbientOcclusion = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tNormal = resource:"materials/default/default_normal_tga_4c6e7391.vtex"
			g_tMetalness = resource:"materials/default/default_mask_tga_344101f8.vtex"
		})#";

	constexpr char k_kv_xray[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"
			F_ADDITIVE_BLEND = 1
			F_BLEND_MODE = 1
			F_TRANSLUCENT = 1
			g_flOpacityScale = 0.45
			g_flFresnelExponent = 0.75
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 0.0
			g_flFresnelMin = 1.0
			g_flToolsVisCubemapReflectionRoughness = 1.0
			g_flBeginMixingRoughness = 1.0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_vColorTint = [1.0, 1.0, 1.0, 0.0]
		})#";

	constexpr char k_kv_xray_ignorez[] = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"
			F_ADDITIVE_BLEND = 1
			F_BLEND_MODE = 1
			F_TRANSLUCENT = 1
			F_DISABLE_Z_BUFFERING = 1
			g_flOpacityScale = 0.45
			g_flFresnelExponent = 0.75
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 0.0
			g_flFresnelMin = 1.0
			g_flToolsVisCubemapReflectionRoughness = 1.0
			g_flBeginMixingRoughness = 1.0
			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tSceneDepth = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_vColorTint = [1.0, 1.0, 1.0, 0.0]
		})#";

	struct velocity_mat_t {
		const char* m_kv;
		const char* m_kv_ignorez; // nullptr = velocity has none: m_kv + z flags
		bool m_alpha = false;     // tf2 ports: translucent variant gets F_TRANSLUCENT ( layer alpha < 255 )
	};

	constexpr velocity_mat_t k_velocity[ mat_style_max ] = {
		{ nullptr, nullptr }, // wireframe = build_kv3
		{ k_kv_liquid, k_kv_liquid_ignorez },
		{ k_kv_metallic, nullptr },
		{ k_kv_matte, k_kv_matte_ignorez },
		{ k_kv_flat, k_kv_flat_ignorez },
		{ k_kv_bloom, k_kv_bloom_ignorez },
		{ k_kv_outlines, k_kv_outlines_ignorez },
		{ k_kv_glow, k_kv_glow_ignorez },
		{ k_kv_electric, nullptr },
		{ k_kv_distortion, k_kv_distortion_ignorez },
		{ k_kv_hologram, k_kv_hologram_ignorez },
		{ k_kv_pearl, nullptr },
		{ k_kv_shaded, nullptr, true },
		{ k_kv_pearlescent, nullptr, true },
		{ k_kv_ambient, nullptr, true },
		{ k_kv_gold, nullptr, true },
		{ k_kv_damascus, nullptr, true },
		{ k_kv_crystal, nullptr, true },
		{ k_kv_wet, nullptr, true },
		{ k_kv_fresnel, nullptr, true },
		{ k_kv_lava, nullptr, true },
		{ k_kv_bubble, nullptr, true },
		{ k_kv_neon, nullptr, true },
		{ k_kv_network, nullptr, true },
		{ k_kv_soap, nullptr, true },
		{ k_kv_aurora, nullptr, true },
		{ k_kv_aquarium, nullptr, true },
		{ k_kv_sky, nullptr, true },
		{ k_kv_grid, nullptr, true },
		{ k_kv_latex, k_kv_latex_ignorez, true },
		{ k_kv_xray, k_kv_xray_ignorez },
	};
	static_assert( sizeof( k_velocity ) / sizeof( k_velocity[ 0 ] ) == mat_style_max );

	/* velocity mats ignore opaque / translucent ( blend is in the kv3 ); xqz = velocity's ignorez copy */
	std::string build_kv3( const int style, const int variant )
	{
		if ( style == mat_style_wireframe ) {
			/* factor 0 = vertex COLOR stream, player mesh has none = black. factor 1 + white override, instance tint = layer colour */
			std::string kv = k_kv3_header;
			kv += "\tshader = \"tools_wireframe.vfx\"\n\tF_WIREFRAME = 1\n\tg_bIgnoreTintAlpha = 0\n\tg_OverrideColorFactor = 1.0\n"
			      "\tg_vOverrideColor = [1.0, 1.0, 1.0, 1.0]\n";
			if ( variant != variant_opaque )
				kv += "\tF_TRANSLUCENT = 1\n";
			if ( variant == variant_xqz )
				kv += "\tF_NO_ZTEST = 1\n";
			return kv + "}";
		}

		const velocity_mat_t& mat = k_velocity[ style ];
		if ( variant == variant_xqz && mat.m_kv_ignorez )
			return mat.m_kv_ignorez;
		std::string kv           = mat.m_kv;
		const std::size_t header = kv.find( "-->" );
		const std::size_t body   = kv.find( '{', header ) + 1;
		if ( variant == variant_xqz )
			kv.insert( body, "\n\t\t\t\tF_DISABLE_Z_BUFFERING = 1\n\t\t\t\tF_DISABLE_Z_WRITE = 1" );
		/* never a duplicate key */
		if ( variant == variant_translucent && mat.m_alpha && kv.find( "F_TRANSLUCENT" ) == std::string::npos )
			kv.insert( body, "\n\t\t\t\tF_TRANSLUCENT = 1" );
		return kv;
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

	std::uint32_t pack_rgba( const c_color& c )
	{
		return static_cast< std::uint32_t >( c[ 0 ] ) | ( static_cast< std::uint32_t >( c[ 1 ] ) << 8 ) | ( static_cast< std::uint32_t >( c[ 2 ] ) << 16 ) |
		       ( static_cast< std::uint32_t >( c[ 3 ] ) << 24 );
	}

	/* csgo draw_layers skips empty slots, keeps order */
	void sync_group( group_t& dst, const std::vector< int >& layers, const std::vector< c_color >& colors )
	{
		int n = 0;
		for ( std::size_t i = 0; i < layers.size( ) && n < chams_max_layers; ++i ) {
			const int style = layers[ i ];
			if ( style < 0 || style > mat_style_max )
				continue;
			dst.m_layers[ n ].m_style.store( style, std::memory_order_relaxed );
			dst.m_layers[ n ].m_rgba.store( pack_rgba( i < colors.size( ) ? colors[ i ] : c_color( 255, 255, 255, 255 ) ), std::memory_order_relaxed );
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

	/* packed m_enemies slot, 0 = no enemy */
	std::uint32_t enemy_state( const int owner )
	{
		for ( const auto& slot : g_chams.m_enemies ) {
			const std::uint32_t state = slot.load( std::memory_order_relaxed );
			if ( static_cast< int >( state & 0xffff ) == owner + 1 )
				return state;
		}
		return 0;
	}

	int kind_of( const int owner )
	{
		const int key = owner + 1;
		if ( owner >= 0 && owner == n_vp_sky::dome_owner( ) )
			return kind_sky;
		if ( g_chams.m_enemy_enable.load( std::memory_order_relaxed ) ) {
			if ( owner >= 0 && enemy_state( owner ) )
				return kind_enemy;
		}
		if ( g_chams.m_local_enable.load( std::memory_order_relaxed ) ) {
			if ( holds( g_chams.m_arms_index, k_max_arms, key ) )
				return kind_arms;
			if ( holds( g_chams.m_weapon_index, k_max_weapons, key ) )
				return kind_weapon;
		}
		if ( n_vp_items::chams_group( owner ) >= 0 )
			return kind_item;
		return kind_none;
	}

	/* what one pass does to a part's primitives. keep = untouched ( the live model ) */
	struct pick_t {
		void* m_material; // nullptr = keep the prim's material, only recolour
		std::uint32_t m_rgba;
		bool m_keep;
	};

	/* scale = fade on top of the layer's own alpha */
	pick_t pick_layer( const group_t& grp, const int layer, const bool occluded, const float scale = 1.f )
	{
		const pick_t keep{ nullptr, 0, true };
		void* const none = n_materials::handle_material( g_chams.m_none.load( std::memory_order_relaxed ) );
		const pick_t hide{ none, 0, !none };

		const int count = grp.m_count.load( std::memory_order_relaxed );
		if ( layer >= count )
			return count == 0 && layer == 0 ? keep : hide;

		const int style    = grp.m_layers[ layer ].m_style.load( std::memory_order_relaxed );
		std::uint32_t rgba = grp.m_layers[ layer ].m_rgba.load( std::memory_order_relaxed );
		rgba               = ( rgba & 0xffffffu ) | ( static_cast< std::uint32_t >( static_cast< float >( rgba >> 24 ) * scale + 0.5f ) << 24 );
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

	void* paint_pass( n_materials::fn_generate_t original, void* desc, void* object, void* view, n_materials::output_buffer_t* buffer, const pick_t& a,
	                  const pick_t& b, const bool split )
	{
		const int before                         = n_materials::buffer_count( buffer );
		n_materials::prim_vector_t* const dispatch = n_materials::dispatch_prims( buffer );
		const int dispatch_before                = dispatch ? dispatch->m_size : 0;

		void* const result = original( desc, object, view, buffer );

		const int after = n_materials::buffer_count( buffer );
		if ( before < 0 || after < before )
			return result;
		seh_paint( buffer, before, after, dispatch, dispatch_before, a, b, split );
		return result;
	}

	void* run_pass( n_materials::fn_generate_t original, void* desc, void* object, void* view, n_materials::output_buffer_t* buffer,
	                const group_t& main, const group_t* alt, const int layer, const bool occluded, const float scale = 1.f )
	{
		const pick_t a = pick_layer( main, layer, occluded, scale );
		return paint_pass( original, desc, object, view, buffer, a, alt ? pick_layer( *alt, layer, occluded, scale ) : a, alt != nullptr );
	}

	/* internal glow = core mat on the model itself: lit from within, fading out to the silhouette. visible = depth tested, occluded = xqz.
	   total = summed alpha, additive passes of up to 255 each ( intensity > 1 ) */
	bool inner_pick( const int owner, pick_t& pick, float& total )
	{
		if ( !g_chams.m_inner_on.load( std::memory_order_relaxed ) )
			return false;
		const int key = owner + 1;
		int visible   = -1;
		float fade    = 1.f;
		bool live     = false;
		for ( const auto& slot : g_chams.m_inner ) {
			const int v = slot.load( std::memory_order_relaxed );
			if ( !v )
				break;
			if ( ( v >> 9 ) == key ) {
				live    = true;
				visible = ( v >> 8 ) & 1;
				fade    = static_cast< float >( v & 255 ) / 255.f;
				break;
			}
		}
		if ( visible < 0 || ( !live && g_chams.m_inner_model.load( std::memory_order_relaxed ) ) )
			return false;
		/* live players: csgo look through the d3d11 mask ( n_inner_glow ), one invisible marker pass. no hook: core mat */
		if ( live && n_inner_glow::marker_ok( visible == 0 ) ) {
			if ( void* const mark = n_materials::handle_material( g_chams.m_mark[ visible ].load( std::memory_order_relaxed ) ) ) {
				total = 255.f;
				pick  = { mark, 0xFF000000u, false };
				return true;
			}
		}
		void* const mat = n_materials::handle_material( g_chams.m_core[ visible ].load( std::memory_order_relaxed ) );
		if ( !mat )
			return false;
		const std::uint32_t rgba = g_chams.m_inner_rgba[ visible ].load( std::memory_order_relaxed );
		total                    = static_cast< float >( rgba >> 24 ) * fade * g_chams.m_inner_intensity.load( std::memory_order_relaxed );
		pick                     = { mat, rgba & 0xFFFFFFu, false };
		return true;
	}

	void* inner_passes( n_materials::fn_generate_t original, void* desc, void* object, void* view, n_materials::output_buffer_t* buffer, pick_t pick,
	                    float total, void* result )
	{
		for ( int i = 0; i < 4 && total >= 1.f; ++i, total -= 255.f ) {
			pick.m_rgba = ( pick.m_rgba & 0xFFFFFFu ) | ( static_cast< std::uint32_t >( ( std::min )( total, 255.f ) ) << 24 );
			result      = paint_pass( original, desc, object, view, buffer, pick, pick, false );
		}
		return result;
	}

	/* opaque scene objects of enemies carry both passes, the translucent pass ( visor glass ) has no live model to paint over them.
	   generate args +0x10 = layer, its required flags +0x480 bit 1 = translucent ( scenesystem 0x18007d7c0 ) */
	bool seh_translucent_pass( const void* args )
	{
		__try {
			const auto* const layer = *reinterpret_cast< const std::uint8_t* const* >( static_cast< const std::uint8_t* >( args ) + 0x10 );
			return layer && ( layer[ 0x480 ] & 2 );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* scene object +0xc0 = owner entity handle, read before any prim moves */
	int seh_order( n_materials::draw_primitive_t* prims, const int count, void* const* xqz, const int xqz_count )
	{
		const auto is_xqz = [ = ]( const n_materials::draw_primitive_t& prim ) {
			for ( int i = 0; i < xqz_count; ++i )
				if ( prim.m_material == xqz[ i ] )
					return true;
			return false;
		};
		const auto is_carried = []( const void* object ) {
			const std::uint32_t handle = *reinterpret_cast< const std::uint32_t* >( static_cast< const std::uint8_t* >( object ) + 0xc0 );
			const std::uint32_t index  = handle & 0x7fff;
			return handle != 0xffffffffu && ( g_chams.m_carried[ index >> 5 ].load( std::memory_order_relaxed ) >> ( index & 31 ) & 1 );
		};
		__try {
			return n_chams_order::reorder( prims, count, is_xqz, is_carried );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	/* game thread, twice a second: what enemies hold is its own scene object, drawn over their occluded pass like the live model */
	void update_carried( )
	{
		static const std::uint32_t owner_offset = SchemaManager::GetOffset( "C_BaseEntity", "m_hOwnerEntity" );
		std::uint32_t bits[ 1024 ]{ };
		if ( owner_offset && EntitySystem::pEntitySystem && g_chams.m_has_xqz.load( std::memory_order_relaxed ) ) {
			const int highest = ( std::min )( EntitySystem::GetHighestEntityIndex( ), 0x7fff );
			for ( int index = 65; index <= highest; index++ ) {
				const auto* const entity = reinterpret_cast< const std::uint8_t* >( EntitySystem::GetEntityByIndex( index ) );
				if ( !entity )
					continue;
				const std::uint32_t owner = *reinterpret_cast< const std::uint32_t* >( entity + owner_offset );
				if ( owner != 0xffffffffu && enemy_state( static_cast< int >( owner & 0x7fff ) ) )
					bits[ index >> 5 ] |= 1u << ( index & 31 );
			}
		}
		for ( int i = 0; i < 1024; i++ )
			g_chams.m_carried[ i ].store( bits[ i ], std::memory_order_relaxed );
	}

	/* game thread: enemy pawns ( csgo is_valid_enemy: other team, not local ), dead ones with ragdoll chams: the cs2 ragdoll is the dead pawn itself.
	   m_hPlayerPawn: m_hPawn turns into the observer pawn on death */
	int update_enemies( int ( &live )[ 64 ], int& live_count )
	{
		static const std::uint32_t pawn_offset = SchemaManager::GetOffset( "CCSPlayerController", "m_hPlayerPawn" );
		const bool ragdolls   = GET_VARIABLE( g_variables.m_chams_ragdolls, bool ) && !GET_VARIABLE( g_variables.m_remove_ragdolls, bool );
		int found             = 0;
		live_count            = 0;
		C_CSPlayerPawn* local = n_materials::local_pawn( );
		if ( local && EntitySystem::pEntitySystem && g_chams.m_enemy_enable.load( std::memory_order_relaxed ) ) {
			const int local_team = local->GetTeamNum( );
			for ( int index = 1; index <= 64 && found < 64; index++ ) {
				C_BaseEntity* controller = EntitySystem::GetEntityByIndex( index );
				if ( !pawn_offset || !controller || !controller->IsEntityPlayerController( ) )
					continue;
				const C_BaseHandle handle( *reinterpret_cast< const std::uint32_t* >( reinterpret_cast< const std::uint8_t* >( controller ) + pawn_offset ) );
				C_BaseEntity* pawn = EntitySystem::GetEntityByHandle( handle );
				if ( !pawn || pawn == local || !pawn->IsEntityPlayer( ) || pawn->GetTeamNum( ) == local_team || ( pawn->GetHealth( ) <= 0 && !ragdolls ) )
					continue;
				const int pawn_index = EntitySystem::GetEntityIndex( pawn );
				const bool alive     = pawn->GetHealth( ) > 0;
				const auto byte      = []( const float a ) { return static_cast< std::uint32_t >( std::clamp( a, 0.f, 1.f ) * 255.f + 0.5f ); };
				const std::uint32_t gate  = alive ? byte( n_sound_esp::player_gate( pawn_index ) ) : 255u;
				const std::uint32_t sound = alive ? byte( n_sound_esp::alpha( pawn_index, GET_VARIABLE( g_variables.m_chams_sound_duration, float ),
				                                                              GET_VARIABLE( g_variables.m_chams_sound_fade, bool ) ) ) : 0u;
				if ( alive )
					live[ live_count++ ] = pawn_index;
				g_chams.m_enemies[ found++ ].store( static_cast< std::uint32_t >( pawn_index + 1 ) | gate << 16 | sound << 24, std::memory_order_relaxed );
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
		g_chams.m_inner_on.store( false, std::memory_order_relaxed );
		n_shot_ghost::reset( );
		return;
	}

	if ( !g_mats_created ) {
		/* damascus / chrome normal are not map resident: unloaded vtex = error checker ( sheen band same ) */
		for ( const char* vtex : { k_white, k_normal, k_normal_gloss, k_normal_satin, k_normal_rough, k_mask, k_waves, k_cracks, k_damascus, k_noise, k_worley, k_fire, k_caustics, k_clouds, k_grid, k_marble, k_spectrum } )
			precache( vtex, 'xetv' );
		for ( int style = 0; style < mat_style_max; ++style ) {
			for ( int variant = 0; variant < variant_max; ++variant ) {
				char name[ 96 ];
				std::snprintf( name, sizeof( name ), "materials/botox/chw_%s_%s.vmat", k_style_names[ style ], k_variant_names[ variant ] );
				g_chams.m_mats[ variant ][ style ].store( create_material( name, build_kv3( style, variant ).c_str( ) ), std::memory_order_relaxed );
			}
		}
		g_chams.m_none.store( create_material( "materials/botox/chm_none.vmat", build_none_kv3( ).c_str( ) ), std::memory_order_relaxed );
		g_chams.m_core[ 0 ].store( create_material( "materials/botox/chi_core_xqz.vmat", k_kv_core_ignorez ), std::memory_order_relaxed );
		g_chams.m_core[ 1 ].store( create_material( "materials/botox/chi_core_z.vmat", k_kv_core ), std::memory_order_relaxed );
		const char* const mark_vis = n_inner_glow::marker_texture( false );
		const char* const mark_occ = n_inner_glow::marker_texture( true );
		if ( mark_vis && mark_occ ) {
			precache( mark_vis, 'xetv' );
			precache( mark_occ, 'xetv' );
			g_chams.m_mark[ 0 ].store( create_material( "materials/botox/chi_mark_xqz.vmat", build_mark_kv3( mark_occ, true ).c_str( ) ), std::memory_order_relaxed );
			g_chams.m_mark[ 1 ].store( create_material( "materials/botox/chi_mark_z.vmat", build_mark_kv3( mark_vis, false ).c_str( ) ), std::memory_order_relaxed );
		}
		g_mats_created = true;
	}

	g_chams.m_enemy_enable.store( GET_VARIABLE( g_variables.m_chams_enable, bool ), std::memory_order_relaxed );
	g_chams.m_local_enable.store( GET_VARIABLE( g_variables.m_chams_local_enable, bool ), std::memory_order_relaxed );
	g_chams.m_inner_rgba[ 0 ].store( pack_rgba( GET_VARIABLE( g_variables.m_inner_glow_invis_color, c_color ) ), std::memory_order_relaxed );
	g_chams.m_inner_rgba[ 1 ].store( pack_rgba( GET_VARIABLE( g_variables.m_inner_glow_vis_color, c_color ) ), std::memory_order_relaxed );
	g_chams.m_inner_intensity.store( GET_VARIABLE( g_variables.m_inner_glow_intensity, float ), std::memory_order_relaxed );
	g_chams.m_inner_on.store( GET_VARIABLE( g_variables.m_inner_glow, bool ), std::memory_order_relaxed );
	g_chams.m_inner_model.store( GET_VARIABLE( g_variables.m_inner_glow_model, bool ), std::memory_order_relaxed );

	sync_group( g_chams.m_enemy_vis, GET_VARIABLE( g_variables.m_chams_visible_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_visible_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_enemy_invis, GET_VARIABLE( g_variables.m_chams_occluded_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_occluded_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_sound, GET_VARIABLE( g_variables.m_chams_sound_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_sound_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_shot, GET_VARIABLE( g_variables.m_chams_shot_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_shot_colors, std::vector< c_color > ) );
	g_chams.m_shot_xqz.store( GET_VARIABLE( g_variables.m_chams_shot_xqz, bool ), std::memory_order_relaxed );
	sync_group( g_chams.m_arms, GET_VARIABLE( g_variables.m_chams_arms_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_arms_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_sleeve, GET_VARIABLE( g_variables.m_chams_sleeve_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_sleeve_colors, std::vector< c_color > ) );
	sync_group( g_chams.m_weapon, GET_VARIABLE( g_variables.m_chams_weapon_layers, std::vector< int > ),
	            GET_VARIABLE( g_variables.m_chams_weapon_colors, std::vector< c_color > ) );
	const bool shot_on = g_chams.m_enemy_enable.load( std::memory_order_relaxed ) && g_chams.m_shot.m_count.load( std::memory_order_relaxed ) > 0;
	bool has_xqz       = g_chams.m_enemy_enable.load( std::memory_order_relaxed ) &&
	               ( g_chams.m_enemy_invis.m_count.load( std::memory_order_relaxed ) > 0 || g_chams.m_sound.m_count.load( std::memory_order_relaxed ) > 0 ||
	                 ( shot_on && g_chams.m_shot_xqz.load( std::memory_order_relaxed ) ) );
	for ( int g = 0; g < 6; ++g ) {
		sync_group( g_chams.m_item_vis[ g ], n_vp_items::chams_layers( g, false ), n_vp_items::chams_colors( g, false ) );
		sync_group( g_chams.m_item_invis[ g ], n_vp_items::chams_layers( g, true ), n_vp_items::chams_colors( g, true ) );
		has_xqz = has_xqz || g_chams.m_item_invis[ g ].m_count.load( std::memory_order_relaxed ) > 0;
	}
	g_chams.m_has_xqz.store( has_xqz, std::memory_order_relaxed );
	{
		/* sky chams: menu id ( 1 + style ) like the esp layer lists */
		static std::vector< int > s_sky_layer( 1 );
		static std::vector< c_color > s_sky_color( 1 );
		s_sky_layer[ 0 ] = GET_VARIABLE( g_variables.m_vp_sky_chams, bool ) ? GET_VARIABLE( g_variables.m_vp_sky_chams_material, int ) : -1;
		s_sky_color[ 0 ] = GET_VARIABLE( g_variables.m_vp_sky_chams_color, c_color );
		sync_group( g_chams.m_sky, s_sky_layer, s_sky_color );
	}

	int live[ 64 ]{ }, live_count = 0;
	const int enemies = update_enemies( live, live_count );
	n_shot_ghost::frame( shot_on, GET_VARIABLE( g_variables.m_chams_shot_duration, float ), live, live_count );

	/* weapons get picked up / dropped: rescan twice a second */
	static int s_frame = 0, s_arms = -1, s_weapons = -1, s_enemies = -1, s_drawn_seen = 0;
	if ( ++s_frame % 30 == 1 ) {
		int arms = 0, weapons = 0;
		update_hud_models( arms, weapons );
		update_carried( );
		const int drawn = g_chams.m_drawn[ kind_enemy ].load( ) + g_chams.m_drawn[ kind_arms ].load( ) + g_chams.m_drawn[ kind_weapon ].load( );
		const bool drawn_news = s_frame % 600 == 1 && drawn != s_drawn_seen;
		if ( arms != s_arms || weapons != s_weapons || enemies != s_enemies || drawn_news ) {
			s_drawn_seen = drawn;
			s_arms    = arms;
			s_weapons = weapons;
			s_enemies = enemies;
			MESSAGE_INFO( "[f_materials] chams targets: enemies %d arms %d weapons %d, drawn so far enemy %d arms %d weapon %d, occluded lists ordered %d", enemies, arms, weapons,
			              g_chams.m_drawn[ kind_enemy ].load( ), g_chams.m_drawn[ kind_arms ].load( ), g_chams.m_drawn[ kind_weapon ].load( ),
			              g_chams.m_ordered.load( ) );
		}
	}
}

std::string n_materials::chams_preview_material( const int style, const bool occluded, const bool opaque )
{
	return style >= 0 && style < mat_style_max ? build_kv3( style, occluded ? variant_xqz : opaque ? variant_opaque : variant_translucent ) : std::string{ };
}

void n_materials::chams_preview_layers( const bool occluded, chams_layer_t* out, int& count )
{
	const group_t& grp = occluded ? g_chams.m_enemy_invis : g_chams.m_enemy_vis;
	count              = g_chams.m_enemy_enable.load( std::memory_order_relaxed ) ? ( std::min )( grp.m_count.load( std::memory_order_relaxed ), chams_max_layers ) : 0;
	for ( int i = 0; i < count; ++i ) {
		out[ i ].style = grp.m_layers[ i ].m_style.load( std::memory_order_relaxed );
		out[ i ].rgba  = grp.m_layers[ i ].m_rgba.load( std::memory_order_relaxed );
	}
}

void n_materials::chams_inner_glow( const inner_glow_target_t* targets, const int n )
{
	int found = 0;
	for ( int i = 0; i < n && found < 64; ++i ) {
		const int fade = static_cast< int >( std::clamp( targets[ i ].fade, 0.f, 1.f ) * 255.f );
		if ( targets[ i ].index >= 0 && fade > 0 )
			g_chams.m_inner[ found++ ].store( ( ( targets[ i ].index + 1 ) << 9 ) | ( targets[ i ].visible ? 256 : 0 ) | fade, std::memory_order_relaxed );
	}
	for ( int i = found; i < 64; ++i )
		g_chams.m_inner[ i ].store( 0, std::memory_order_relaxed );
}

int n_materials::chams_order( draw_primitive_t* prims, const int count )
{
	if ( !g_chams.m_has_xqz.load( std::memory_order_relaxed ) )
		return 0;
	void* xqz[ mat_style_max ];
	int xqz_count = 0;
	for ( const auto& handle : g_chams.m_mats[ variant_xqz ] )
		if ( void* const material = handle_material( handle.load( std::memory_order_relaxed ) ) )
			xqz[ xqz_count++ ] = material;
	const int ours = xqz_count ? seh_order( prims, count, xqz, xqz_count ) : 0;
	if ( ours )
		g_chams.m_ordered.fetch_add( 1, std::memory_order_relaxed );
	return ours;
}

bool n_materials::chams_generate( const fn_generate_t original, void* desc, void* object, void* view, output_buffer_t* buffer, const int owner,
                                  void*& result )
{
	if ( g_ctx.m_unloading )
		return false;
	const int kind = kind_of( owner );

	pick_t glow{ };
	float glow_total = 0.f;
	const bool inner = inner_pick( owner, glow, glow_total );
	if ( kind == kind_none ) {
		if ( !inner )
			return false;
		result = inner_passes( original, desc, object, view, buffer, glow, glow_total, original( desc, object, view, buffer ) );
		return true;
	}


	const group_t* vis   = &g_chams.m_weapon;
	const group_t* invis = nullptr;
	const group_t* alt   = nullptr;
	float esp_alpha = 1.f, sound_alpha = 0.f;
	if ( kind == kind_enemy ) {
		const std::uint32_t state = enemy_state( owner );
		esp_alpha                 = static_cast< float >( state >> 16 & 255 ) / 255.f;
		sound_alpha               = static_cast< float >( state >> 24 ) / 255.f;
		vis   = &g_chams.m_enemy_vis;
		invis = &g_chams.m_enemy_invis;
	} else if ( kind == kind_arms ) {
		vis = &g_chams.m_arms;
		alt = &g_chams.m_sleeve;
	} else if ( kind == kind_item ) {
		const int g = ( std::clamp )( n_vp_items::chams_group( owner ), 0, 5 );
		vis         = &g_chams.m_item_vis[ g ];
		invis       = &g_chams.m_item_invis[ g ];
		static bool s_logged = false;
		if ( !s_logged ) {
			s_logged = true;
			MESSAGE_INFO( "[vp_items] item chams drawn: owner %d group %d", owner, g );
		}
	} else if ( kind == kind_sky ) {
		/* the dome's own nuke material never draws: layer only ( amphs draw_ghost ) */
		vis = &g_chams.m_sky;
	}

	const bool xqz_pass   = invis && !seh_translucent_pass( view );
	const int sound_count = xqz_pass && sound_alpha > 0.f ? g_chams.m_sound.m_count.load( std::memory_order_relaxed ) : 0;
	const int invis_count = xqz_pass && esp_alpha > 0.f ? invis->m_count.load( std::memory_order_relaxed ) : 0;
	const int vis_count   = esp_alpha <= 0.f ? 0 : ( std::max )( vis->m_count.load( std::memory_order_relaxed ), alt ? alt->m_count.load( std::memory_order_relaxed ) : 0 );
	if ( !sound_count && !invis_count && !vis_count && !inner )
		return false;

	/* botox csgo draw_player order: sound, occluded, then the visible layers or the live model over both */
	for ( int layer = 0; layer < sound_count; ++layer )
		result = run_pass( original, desc, object, view, buffer, g_chams.m_sound, nullptr, layer, true, sound_alpha );
	for ( int layer = 0; layer < invis_count; ++layer )
		result = run_pass( original, desc, object, view, buffer, *invis, nullptr, layer, true, esp_alpha );

	if ( vis_count ) {
		/* visible layers can be see-through: the live model first wipes the occluded pass where the enemy is in sight ( order = hk_sort ) */
		if ( invis_count || sound_count )
			original( desc, object, view, buffer );
		for ( int layer = 0; layer < vis_count; ++layer )
			result = run_pass( original, desc, object, view, buffer, *vis, alt, layer, false );
	} else
		result = original( desc, object, view, buffer );
	if ( inner )
		result = inner_passes( original, desc, object, view, buffer, glow, glow_total, result );

	g_chams.m_drawn[ kind ].fetch_add( 1, std::memory_order_relaxed );
	return true;
}

bool n_materials::chams_ghost( const fn_generate_t original, void* desc, void* object, void* view, output_buffer_t* buffer, void*& result )
{
	float alpha = 0.f;
	if ( !n_shot_ghost::find( object, alpha ) )
		return false;
	if ( alpha <= 0.f || g_ctx.m_unloading )
		return true;
	const bool occluded = g_chams.m_shot_xqz.load( std::memory_order_relaxed );
	const int count     = g_chams.m_shot.m_count.load( std::memory_order_relaxed );
	for ( int layer = 0; layer < count; ++layer ) {
		const pick_t pick = pick_layer( g_chams.m_shot, layer, occluded, alpha );
		/* keep = material missing: would be a plain second player */
		if ( !pick.m_keep )
			result = paint_pass( original, desc, object, view, buffer, pick, pick, false );
	}
	return true;
}
