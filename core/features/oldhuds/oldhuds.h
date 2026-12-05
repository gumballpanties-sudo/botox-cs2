#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "../features.h"
#include "../../menu/menu_deps.h"
#include "../../menu/menu.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/functions/trace_manager.h"

/* f_oldhuds: botox csgo cod4 / gta sa / urban terror huds on cs2. shared game side ( schema reads, events, overview radar
   out of the vpks ) + render side ( d3d11 textures, blend / sampler callbacks, image decode ). per hud code: cod4.cpp gta.cpp urt.cpp */
namespace n_oldhuds
{
	/* ms since module load, any thread */
	int now_ms( );
	void log( const char* fmt, ... );

	/* ---- game thread ---- */
	struct view_t {
		float m_angles[ 3 ]{ };
		float m_origin[ 3 ]{ };
		float m_fov = 90.f;
		bool m_valid = false;
	};
	view_t view( );
	std::string map( );
	bool in_game( );
	float curtime( );
	bool window_focused( );

	std::uint32_t offset( const char* cls, const char* field );
	template< class T >
	T* at( const void* base, const std::uint32_t off )
	{
		return base && off ? reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + off ) : nullptr;
	}
	template< class T >
	T get( const void* base, const char* cls, const char* field, const T fallback = T{ } )
	{
		const T* p = at< T >( base, offset( cls, field ) );
		return p ? *p : fallback;
	}

	C_BaseEntity* from_handle( std::uint32_t handle );
	const char* class_name( const void* entity );
	CCSPlayerController* controller( int index );
	int controller_index( const void* controller );
	C_BaseEntity* player_pawn( const void* controller );
	void* pawn_controller( const void* pawn );
	int team( const void* entity );
	bool dormant( C_BaseEntity* entity );
	bool origin( C_BaseEntity* entity, float out[ 3 ] );
	float eye_yaw( const void* pawn );
	std::string name( const void* controller );
	std::string place( const void* pawn );

	/* who the hud shows: local, or the player followed in eye / chase. csgo e_obs_mode numbering */
	enum e_obs : int { obs_none = 0, obs_deathcam, obs_freezecam, obs_fixed, obs_in_eye, obs_chase, obs_roaming };
	struct subject_t {
		CCSPlayerController* m_local_controller = nullptr;
		C_BaseEntity* m_local_pawn              = nullptr; // player pawn ( m_hPlayerPawn ), valid while dead
		C_BaseEntity* m_pawn                    = nullptr; // drawn player pawn
		void* m_controller                      = nullptr;
		int m_local_index = 0, m_index = 0;
		int m_obs_mode    = obs_none;
		bool m_local_alive = false, m_following = false;
	};
	bool subject( subject_t& out );

	struct weapon_t {
		C_BaseEntity* m_entity = nullptr;
		std::uint32_t m_handle = 0;
		int m_def = 0;
		int m_clip = 0, m_reserve = 0, m_clip_max = 0, m_reserve_max = 0, m_ammo_type = -1;
		bool m_full_auto = false, m_burst = false, m_vdata = false;
		float m_max_speed = 250.f, m_inaccuracy_stand = 0.f, m_accuracy_penalty = 0.f;
	};
	std::vector< weapon_t > weapons( C_BaseEntity* pawn, std::uint32_t& active_handle );
	int ammo( C_BaseEntity* pawn, int ammo_type );
	const char* weapon_class( int def );
	/* localized #SFUI_WPNHUD_ name, classname minus weapon_ when the token misses */
	std::string weapon_hud_name( int def );
	/* last CreateMove buttons ( IN_* ), game thread */
	std::uint64_t buttons( );
	int weapon_def( std::string name );
	std::uint32_t weapon_icon( int def );
	bool is_knife( int def );
	bool is_grenade( int def );
	bool is_sniper( int def );

	struct rules_t {
		bool m_valid = false, m_warmup = false, m_freeze = false;
		float m_warmup_end = 0.f, m_round_start = 0.f;
		int m_round_time = 0, m_rounds_played = 0;
	};
	rules_t rules( );
	int convar_int( const char* name, int fallback );
	float convar_float( const char* name, float fallback );
	/* C_CSTeam scores [ 2 ] = T, [ 3 ] = CT */
	void team_scores( int out[ 4 ] );
	bool bombsites( float a[ 3 ], float b[ 3 ] );
	/* ticking C_PlantedC4, else the C_C4 ( carrier pawn in m_owner ) */
	struct bomb_t {
		bool m_have = false, m_planted = false;
		float m_pos[ 3 ]{ };
		float m_blow = 0.f, m_defuse_end = 0.f, m_defuse_length = 10.f;
		bool m_being_defused = false;
		C_BaseEntity* m_owner = nullptr;
	};
	bomb_t bomb( );

	int event_int( void* event, const char* key, int fallback = 0 );
	bool event_bool( void* event, const char* key, bool fallback = false );
	std::string event_string( void* event, const char* key );
	C_BaseEntity* event_pawn( void* event, const char* key );

	struct trace_t {
		float m_fraction = 1.f;
		float m_end[ 3 ]{ };
		C_BaseEntity* m_entity = nullptr;
	};
	bool trace( const float from[ 3 ], const float to[ 3 ], std::uint64_t mask, trace_t& out );

	/* game thread edge: true once per press, false while the menu is open / window unfocused */
	bool key_pressed( int vk, bool& was_down );

	/* resource/overviews/<map>.txt + panorama/images/overheadmaps/<map>_radar_psd.vtex_c out of the vpks, loaded on a worker */
	struct overview_t {
		std::string m_map{ };
		bool m_have = false;
		float m_pos_x = 0.f, m_pos_y = 0.f, m_scale = 1.f;
		float m_bomb[ 2 ][ 2 ]{ { -1.f, -1.f }, { -1.f, -1.f } }; // bombA_x / _y, bombB_x / _y ( 0..1 of the map square )
	};
	overview_t overview( );
	/* render thread */
	ID3D11ShaderResourceView* overview_texture( );

	/* any hud: cl_draw_only_deathnotices 1 + crosshair 0 while wanted, saved values back after */
	void stock_hud( bool want );

	/* ---- render thread ---- */
	ID3D11Device* device( );
	ID3D11DeviceContext* context( );
	ID3D11ShaderResourceView* make_texture( int w, int h, const void* bgra );
	/* png / jpg / bmp ( wic ) -> straight alpha bgra */
	bool decode_image( const std::vector< std::uint8_t >& file, int& w, int& h, std::vector< std::uint8_t >& bgra );
	/* user data: 1 multiply ( dst color, zero ), 2 additive ( src alpha, one ), 3 opaque; ResetRenderState ends it */
	void cb_blend( const ImDrawList*, const ImDrawCmd* cmd );
	/* user data: 0 wrap, 1 border ( transparent black ), 2 clamp; ResetRenderState ends it */
	void cb_sampler( const ImDrawList*, const ImDrawCmd* cmd );
	inline void* cb_data( const int v ) { return reinterpret_cast< void* >( static_cast< std::uintptr_t >( v ) ); }

	/* ---- assets ---- */
	inline constexpr const char* k_cache_root = "C:\\botox-cs2\\";
	inline constexpr const char* k_assets_url = "https://raw.githubusercontent.com/gumballpanties-sudo/botox-assets/main/";
	bool download( const std::string& url, const std::string& path );
	bool read_file( const std::string& path, std::vector< std::uint8_t >& out );
	void make_dirs( const std::string& file_path );
	/* detached loaders still running ( shutdown waits for 0 ) */
	std::atomic< int >& workers( );

	/* killfeed air kill wings ( m_killfeed_air_icon ) */
	void draw_air_wings( ImDrawList* list, float x, float y, float size, ImU32 fill, ImU32 outline, float thickness );

	/* ---- per hud ---- */
	namespace cod4
	{
		bool enabled( );
		void paint( );
		void event( void* event, const char* name );
		void render( );
		void release( );
		void level( );
		void chat( const char* text, int sender, bool html );
	}
	namespace gta
	{
		bool enabled( );
		bool ready( );
		void paint( );
		void event( void* event, const char* name );
		void render( );
		void release( );
		void level( );
		void chat( const char* text, int sender, bool html );
	}
	namespace urt
	{
		bool enabled( );
		void paint( );
		void event( void* event, const char* name );
		void render( );
		void release( );
		void level( );
		void chat( const char* text, int sender, bool html );
	}

	/* chat line in ( text utf8, sender controller index, html = server / panorama formatted ). no cs2 chat hook calls it yet */
	void on_chat( const char* text, int sender, bool html );
}
