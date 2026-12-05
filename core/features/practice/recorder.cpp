#include "practice.h"
#include "approach_plan.h"
#include "../prediction/run_command_trial.h"

#include "../../../ext/json/json.hpp"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

/* botox csgo movement_recorder.cpp on cs2. one frame = one cmd number: CreateMove runs several passes per cmd, the first pass
   decides ( keys, approach, next frame ), every pass writes the decision again ( the game rebuilds the cmd ), the last pass
   is what gets recorded. frames keep the cmd's subtick move steps. state is guarded by g_movement_recorder.m_clips_mutex;
   the menu calls the impl_t methods while holding it, so they only post requests */
using json = nlohmann::json;

namespace
{
	constexpr const char* k_root_dir    = "C:\\botox-cs2\\recordings";
	constexpr float k_start_radius      = 28.f;
	constexpr float k_preview_line_dist = 300.f;
	constexpr float k_pos_close_eps     = 0.1f;
	constexpr float k_approach_give_up  = 3.f;
	constexpr float k_indicator_lerp_k  = 6.f;
	constexpr float k_clip_min_seconds  = 0.2f;
	constexpr std::size_t k_clip_history = 8;
	constexpr int k_tickrate            = 64;
	constexpr float k_interval          = 1.f / 64.f;

	constexpr std::uint32_t k_base_bits    = BASE_BITS_FORWARDMOVE | BASE_BITS_LEFTMOVE | BASE_BITS_UPMOVE | BASE_BITS_MOUSEDX | BASE_BITS_MOUSEDY;
	constexpr std::uint32_t k_step_bits    = MOVESTEP_BITS_BUTTON | MOVESTEP_BITS_PRESSED | MOVESTEP_BITS_WHEN | MOVESTEP_BITS_ANALOG_FORWARD_DELTA |
	                                      MOVESTEP_BITS_ANALOG_LEFT_DELTA | MOVESTEP_BITS_ANALOG_PITCH_DELTA | MOVESTEP_BITS_ANALOG_YAW_DELTA;

	struct step_t {
		std::uint64_t buttons = 0;
		std::uint32_t bits    = 0;
		bool pressed          = false;
		float when = 0.f, fwd = 0.f, left = 0.f, pitch = 0.f, yaw = 0.f;
	};

	struct frame_t {
		std::uint32_t cmd = 0;
		float view_pitch = 0.f, view_yaw = 0.f;
		float forward = 0.f, left = 0.f, up = 0.f;
		std::uint64_t buttons = 0, changed = 0, scroll = 0;
		std::uint32_t base_bits = 0;
		int mouse_dx = 0, mouse_dy = 0;
		std::vector< step_t > steps{ };
		int weapon_def = 0, weapon_slot = -1;
		Vector3D position{ }, velocity{ };
		bool has_velocity = false, has_duck = false;
		float duck_amount = 0.f;
	};

	struct clip_t {
		std::string filename, display_name, map;
		int tickrate = k_tickrate;
		std::vector< frame_t > frames;

		std::string label( ) const { return tickrate == k_tickrate ? display_name : display_name + " (" + std::to_string( tickrate ) + " tick)"; }
	};

	struct buffered_t {
		std::vector< frame_t > frames;
		bool rolled = false;
		std::string saved_as;
	};

	/* start of the cmd's tick ( first pass: the pawn sits where the last cmd left it ) */
	struct pre_t {
		bool valid = false, grounded = false, alive = false;
		int move_type = 0;
		Vector3D origin{ }, velocity{ }, eye{ };
		float duck = 0.f, friction = 1.f, max_speed = 250.f;
	};

	enum e_plan { plan_none, plan_approach, plan_replay };
	struct plan_t {
		int kind = plan_none;
		n_approach::act_t act{ };
		n_approach::v2_t dir{ };
		bool duck = false, view = false;
		Vector3D view_angles{ };
		std::size_t frame = 0;
	};

	enum e_req { req_refresh, req_delete, req_save_buffered, req_clear_history, req_apply_editor };
	struct req_t {
		int kind          = req_refresh;
		std::size_t index = 0;
		int ts = 0, te = 0;
		std::string name{ };
	};

	std::mutex& rec_mutex( ) { return g_movement_recorder.m_clips_mutex; }

	/* ---- game thread state ( under rec_mutex ) ---- */
	std::vector< clip_t > s_clips;
	std::deque< buffered_t > s_history;
	bool s_recording = false;
	std::vector< frame_t > s_rec_frames;
	std::deque< frame_t > s_clip_session;
	bool s_clip_active = false, s_clip_rolled = false;
	int s_clip_still = 0;
	std::vector< frame_t > s_play_capture;
	float s_play_max_drift = 0.f;
	int s_play_drift_tick  = -1;
	bool s_playing = false, s_wish = false;
	std::size_t s_play_idx = 0;
	int s_approach_ticks   = 0;
	float s_step_realtime = 0.f, s_smooth_t0 = 0.f, s_render_start = 0.f;
	Vector3D s_smooth_from{ }, s_lock_view{ };
	std::vector< frame_t > s_play_frames;
	std::string s_active_name, s_map;
	bool s_round_frozen = false, s_dirty = true;
	std::vector< float > s_point_progress;
	float s_last_refresh = -100.f;
	std::size_t s_stamp  = 0;
	std::uint64_t s_user_mask = 0, s_user_mask_prev = 0;
	std::uint32_t s_cmd = 0;
	pre_t s_pre{ };
	plan_t s_plan{ };
	float s_weapon_cmd_time = -1.f;
	bool s_enter_was = false;

	/* ---- requests ( any thread ) ---- */
	std::atomic< unsigned > s_actions{ 0u };
	std::mutex s_req_mutex;
	std::vector< req_t > s_reqs;

	void post( req_t req )
	{
		std::scoped_lock lock( s_req_mutex );
		s_reqs.push_back( std::move( req ) );
	}

	/* ---- editor ( render thread owns it; atomics mirror it for the game thread's route preview ) ---- */
	std::atomic< int > s_editor_req{ -1 };
	std::atomic< bool > s_ed_open{ false };
	std::atomic< int > s_ed_index{ -1 }, s_ed_ts{ 0 }, s_ed_te{ 0 };
	char s_ed_name[ 128 ]{ };
	int s_ed_ts_local = 0, s_ed_te_local = 0;
	bool s_ed_ignore_enter = false, s_ed_esc_was = false, s_ed_enter_was = false;

	/* ---- render snapshot ---- */
	struct hud_t {
		bool in_game = false, enabled = false;
		bool recording = false, playing = false, wish = false, clip_active = false;
		std::size_t rec_ticks = 0, play_idx = 0, play_size = 0, clip_ticks = 0, last_clip = 0;
		bool has_last = false, last_saved = false;
	};
	std::mutex s_hud_mutex;
	hud_t s_hud{ };
	float s_indicator_alpha = 0.f;

	void log( const char* fmt, ... )
	{
		char buffer[ 512 ]{ };
		va_list args;
		va_start( args, fmt );
		vsnprintf( buffer, sizeof( buffer ), fmt, args );
		va_end( args );
		MESSAGE_INFO( "[f_practice] REC: %s", buffer );
	}

	float wrap_180( float a )
	{
		while ( a > 180.f )
			a -= 360.f;
		while ( a < -180.f )
			a += 360.f;
		return a;
	}

	float smoothstep01( float t )
	{
		t = std::clamp( t, 0.f, 1.f );
		return t * t * ( 3.f - 2.f * t );
	}

	float len2d( const Vector3D& v ) { return std::sqrt( v.x * v.x + v.y * v.y ); }

	bool camera_locked( ) { return GET_VARIABLE( g_variables.m_movement_rec_lockva, bool ) || GET_VARIABLE( g_variables.m_movement_rec_yaw, int ) != 0; }

	bool owns_cmd( ) { return s_playing || s_wish; }

	std::string sanitize_clip_name( std::string name )
	{
		for ( char& ch : name )
			if ( ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '/' || ch == '\\' || ch == '|' || ch == '?' || ch == '*' )
				ch = '_';
		while ( !name.empty( ) && std::isspace( static_cast< unsigned char >( name.front( ) ) ) )
			name.erase( name.begin( ) );
		while ( !name.empty( ) && std::isspace( static_cast< unsigned char >( name.back( ) ) ) )
			name.pop_back( );
		return name;
	}

	std::filesystem::path root_path( ) { return std::filesystem::path( k_root_dir ); }

	void ensure_root( )
	{
		std::error_code ec;
		if ( !std::filesystem::exists( root_path( ), ec ) )
			std::filesystem::create_directories( root_path( ), ec );
	}

	std::filesystem::path unique_clip_path( std::string& display_name )
	{
		display_name = sanitize_clip_name( display_name );
		if ( display_name.empty( ) )
			display_name = "Clip";
		auto path = root_path( ) / ( display_name + ".mr" );
		if ( !std::filesystem::exists( path ) )
			return path;
		const std::string base = display_name;
		for ( int i = 1; i < 1000; ++i ) {
			display_name = base + " " + std::to_string( i );
			path         = root_path( ) / ( display_name + ".mr" );
			if ( !std::filesystem::exists( path ) )
				return path;
		}
		return path;
	}

	/* items_game def ids: knife / taser 3, grenades 4, c4 5, pistols 2, rest 1 */
	int def_slot( const int def )
	{
		if ( def <= 0 )
			return -1;
		if ( def == 31 || def == 42 || def == 59 || ( def >= 500 && def < 600 ) )
			return 3;
		if ( def >= 43 && def <= 48 )
			return 4;
		if ( def == 49 )
			return 5;
		for ( const int pistol : { 1, 2, 3, 4, 30, 32, 36, 61, 63, 64 } )
			if ( def == pistol )
				return 2;
		return 1;
	}

	int active_def( )
	{
		C_BaseEntity* const weapon = reinterpret_cast< C_BaseEntity* >( Globals::ActiveWeapon );
		return weapon ? static_cast< int >( weapon->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( ) ) : 0;
	}

	/* ---- cmd io ---- */
	int step_count( CBaseUserCmdPB* base )
	{
		auto& field = base->SubtickMoves;
		return field.pRep ? std::min( field.nCurrentSize, field.pRep->nAllocatedSize ) : 0;
	}

	/* a zeroed step behind the used ones: spare one when there is one, else a new arena message ( project CreateSubTickMoveStep path ) */
	CSubtickMoveStep* acquire_step( CBaseUserCmdPB* base )
	{
		auto& field             = base->SubtickMoves;
		CSubtickMoveStep* step = nullptr;
		if ( field.pRep && field.nCurrentSize < field.pRep->nAllocatedSize ) {
			step = field.pRep->tElements[ field.nCurrentSize ];
			if ( step )
				field.nCurrentSize++;
		}
		if ( !step ) {
			step = CSubtickMoveStep::Create( field.pArena );
			if ( !step )
				return nullptr;
			field.Add( step );
		}
		step->HasBits            = 0;
		step->Buttons            = 0;
		step->Pressed            = false;
		step->When               = 0.f;
		step->AnalogForwardDelta = 0.f;
		step->AnalogLeftDelta    = 0.f;
		step->AnalogPitchDelta   = 0.f;
		step->AnalogYawDelta     = 0.f;
		return step;
	}

	void set_view( CUserCmd* cmd, const Vector3D& view )
	{
		if ( Vector3D* angles = cmd->GetViewAngles( ) ) {
			angles->x = view.x;
			angles->y = view.y;
			angles->z = 0.f;
		}
		/* subtick shoot angles follow the sent view */
		auto& history = cmd->CSGOUserCmd.InputHistoryEntry;
		if ( !history.pRep )
			return;
		const int count = std::min( history.nCurrentSize, history.pRep->nAllocatedSize );
		for ( int i = 0; i < count; i++ )
			if ( CSGOInputHistoryEntryPB* entry = history.pRep->tElements[ i ]; entry && entry->ViewAngles )
				entry->ViewAngles->Angle = Vector3D( view.x, view.y, 0.f );
	}

	frame_t make_frame( CUserCmd* cmd, const pre_t& pre )
	{
		frame_t f{ };
		CBaseUserCmdPB* base = cmd->Base( );
		f.cmd                = cmd->CommandNumber;
		if ( const Vector3D* view = cmd->GetViewAngles( ) ) {
			f.view_pitch = view->x;
			f.view_yaw   = view->y;
		}
		f.forward   = base->ForwardMove;
		f.left      = base->SideMove;
		f.up        = base->UpMove;
		f.mouse_dx  = base->MouseDX;
		f.mouse_dy  = base->MouseDY;
		f.base_bits = base->HasBits & k_base_bits;
		f.buttons   = cmd->ButtonState.Value;
		f.changed   = cmd->ButtonState.ValueChanged;
		f.scroll    = cmd->ButtonState.ValueScroll;
		const int count = step_count( base );
		f.steps.reserve( static_cast< std::size_t >( count ) );
		for ( int i = 0; i < count; i++ ) {
			const CSubtickMoveStep* s = base->SubtickMoves.pRep->tElements[ i ];
			if ( !s )
				continue;
			f.steps.push_back( { s->Buttons, s->HasBits & k_step_bits, s->Pressed, s->When, s->AnalogForwardDelta, s->AnalogLeftDelta, s->AnalogPitchDelta,
			                     s->AnalogYawDelta } );
		}
		f.position     = pre.origin;
		f.velocity     = pre.velocity;
		f.has_velocity = pre.valid;
		f.duck_amount  = pre.duck;
		f.has_duck     = pre.valid;
		f.weapon_def   = active_def( );
		f.weapon_slot  = def_slot( f.weapon_def );
		return f;
	}

	void replay_frame( CUserCmd* cmd, const frame_t& f )
	{
		CBaseUserCmdPB* base = cmd->Base( );
		base->ForwardMove    = f.forward;
		base->SideMove       = f.left;
		base->UpMove         = f.up;
		base->MouseDX        = f.mouse_dx;
		base->MouseDY        = f.mouse_dy;
		base->HasBits        = ( base->HasBits & ~k_base_bits ) | f.base_bits;
		set_view( cmd, Vector3D( f.view_pitch, f.view_yaw, 0.f ) );

		cmd->ButtonState.Value        = f.buttons;
		cmd->ButtonState.ValueChanged = f.changed;
		cmd->ButtonState.ValueScroll  = f.scroll;
		cmd->SyncButtonsPB( );

		base->SubtickMoves.nCurrentSize = 0;
		for ( const step_t& s : f.steps ) {
			CSubtickMoveStep* step = acquire_step( base );
			if ( !step )
				break;
			step->HasBits            = s.bits;
			step->Buttons            = s.buttons;
			step->Pressed            = s.pressed;
			step->When               = s.when;
			step->AnalogForwardDelta = s.fwd;
			step->AnalogLeftDelta    = s.left;
			step->AnalogPitchDelta   = s.pitch;
			step->AnalogYawDelta     = s.yaw;
		}
	}

	pre_t capture( C_CSPlayerPawn* pawn )
	{
		pre_t p{ };
		if ( !pawn || !pawn->GetSceneNode( ) )
			return p;
		p.valid     = true;
		p.alive     = pawn->IsEntityAlive( );
		p.grounded  = ( pawn->GetFlags( ) & FL_ONGROUND ) != 0;
		p.move_type = pawn->GetMoveType( );
		p.origin    = pawn->GetSceneNode( )->GetAbsOrigin( );
		/* predicted, not the render origin: steering off the interpolated one lags up to a tick */
		if ( float o[ 3 ]; RunCommandTrial::PredictedOrigin( pawn, o ) )
			p.origin = Vector3D( o[ 0 ], o[ 1 ], o[ 2 ] );
		p.velocity  = pawn->GetAbsVelocity( );
		p.eye       = pawn->GetEyePosition( );
		if ( CPlayerMovementServices* ms = pawn->GetMovementServices( ) ) {
			p.duck     = ms->GetDuckAmount( );
			p.friction = ms->GetSurfaceFriction( );
			if ( ms->GetMaxSpeed( ) > 1.f )
				p.max_speed = ms->GetMaxSpeed( );
		}
		return p;
	}

	/* ---- clips / files ---- */
	json frame_json( const frame_t& f )
	{
		json j;
		j[ "vpx" ] = f.view_pitch;
		j[ "vpy" ] = f.view_yaw;
		j[ "fwd" ] = f.forward;
		j[ "lm" ]  = f.left;
		j[ "up" ]  = f.up;
		j[ "btn" ] = f.buttons;
		j[ "bc" ]  = f.changed;
		j[ "bs" ]  = f.scroll;
		j[ "bb" ]  = f.base_bits;
		j[ "mdx" ] = f.mouse_dx;
		j[ "mdy" ] = f.mouse_dy;
		j[ "wd" ]  = f.weapon_def;
		j[ "ws" ]  = f.weapon_slot;
		j[ "px" ]  = f.position.x;
		j[ "py" ]  = f.position.y;
		j[ "pz" ]  = f.position.z;
		j[ "vx" ]  = f.velocity.x;
		j[ "vy" ]  = f.velocity.y;
		j[ "vz" ]  = f.velocity.z;
		if ( f.has_duck )
			j[ "da" ] = f.duck_amount;
		if ( !f.steps.empty( ) ) {
			json steps = json::array( );
			for ( const step_t& s : f.steps )
				steps.push_back( json::array( { s.buttons, s.bits, s.pressed, s.when, s.fwd, s.left, s.pitch, s.yaw } ) );
			j[ "st" ] = std::move( steps );
		}
		return j;
	}

	frame_t frame_from( const json& j )
	{
		frame_t f{ };
		f.view_pitch   = j.value( "vpx", 0.f );
		f.view_yaw     = j.value( "vpy", 0.f );
		f.forward      = j.value( "fwd", 0.f );
		f.left         = j.value( "lm", 0.f );
		f.up           = j.value( "up", 0.f );
		f.buttons      = j.value( "btn", std::uint64_t{ 0 } );
		f.changed      = j.value( "bc", std::uint64_t{ 0 } );
		f.scroll       = j.value( "bs", std::uint64_t{ 0 } );
		f.base_bits    = j.value( "bb", k_base_bits ) & k_base_bits;
		f.mouse_dx     = j.value( "mdx", 0 );
		f.mouse_dy     = j.value( "mdy", 0 );
		f.weapon_def   = j.value( "wd", 0 );
		f.weapon_slot  = j.value( "ws", -1 );
		f.position     = Vector3D( j.value( "px", 0.f ), j.value( "py", 0.f ), j.value( "pz", 0.f ) );
		f.has_velocity = j.contains( "vx" );
		f.velocity     = Vector3D( j.value( "vx", 0.f ), j.value( "vy", 0.f ), j.value( "vz", 0.f ) );
		f.has_duck     = j.contains( "da" );
		f.duck_amount  = j.value( "da", 0.f );
		if ( const auto it = j.find( "st" ); it != j.end( ) && it->is_array( ) )
			for ( const json& s : *it )
				if ( s.is_array( ) && s.size( ) == 8 )
					f.steps.push_back( { s[ 0 ].get< std::uint64_t >( ), s[ 1 ].get< std::uint32_t >( ) & k_step_bits, s[ 2 ].get< bool >( ), s[ 3 ].get< float >( ),
					                     s[ 4 ].get< float >( ), s[ 5 ].get< float >( ), s[ 6 ].get< float >( ), s[ 7 ].get< float >( ) } );
		return f;
	}

	bool read_clip( const std::filesystem::path& path, clip_t& out )
	{
		std::ifstream in( path );
		if ( !in.good( ) || in.peek( ) == std::ifstream::traits_type::eof( ) )
			return false;
		const json j = json::parse( in, nullptr, false );
		/* botox csgo .mr ( no "lm" / steps, csgo move scale ) never replays on cs2 */
		if ( j.is_discarded( ) || !j.is_object( ) || !j.contains( "frames" ) || !j[ "frames" ].is_array( ) || j.value( "game", std::string( ) ) != "cs2" )
			return false;
		try {
			out.frames.clear( );
			out.map          = j.value( "map", std::string{ } );
			out.tickrate     = j.value( "tick", k_tickrate );
			out.filename     = path.filename( ).string( );
			out.display_name = path.stem( ).string( );
			for ( const json& jf : j[ "frames" ] )
				out.frames.push_back( frame_from( jf ) );
		} catch ( ... ) {
			return false;
		}
		if ( out.map.empty( ) )
			if ( const auto sp = out.display_name.find( ' ' ); sp != std::string::npos )
				out.map = out.display_name.substr( 0, sp );
		return true;
	}

	/* tmp + rename: a crash or full disk mid write never leaves a half .mr */
	bool write_clip( const std::filesystem::path& path, const clip_t& clip ) try {
		json j;
		j[ "game" ]   = "cs2";
		j[ "map" ]    = clip.map;
		j[ "tick" ]   = clip.tickrate;
		j[ "frames" ] = json::array( );
		for ( const frame_t& f : clip.frames )
			j[ "frames" ].push_back( frame_json( f ) );

		auto tmp = path;
		tmp += ".tmp";
		{
			std::ofstream out( tmp, std::ios::trunc );
			if ( !out.good( ) )
				return false;
			out << j.dump( );
			out.close( );
			if ( out.fail( ) )
				return false;
		}
		std::error_code ec;
		std::filesystem::rename( tmp, path, ec );
		if ( ec ) {
			log( "rename %s failed: %s", path.filename( ).string( ).c_str( ), ec.message( ).c_str( ) );
			std::filesystem::remove( tmp, ec );
			return false;
		}
		return true;
	} catch ( const std::exception& e ) {
		/* json dump / filesystem throw inside create_move = game crash */
		log( "write threw: %s", e.what( ) );
		return false;
	}

	bool playable( const clip_t& clip ) { return !clip.frames.empty( ) && clip.tickrate == k_tickrate; }

	int& selected_clip( ) { return g_movement_recorder.m_selected_clip; }

	void refresh_clips( const bool only_if_changed )
	{
		ensure_root( );
		std::vector< std::filesystem::path > files;
		std::wstring stamp( s_map.begin( ), s_map.end( ) );
		std::error_code ec;
		for ( const auto& entry : std::filesystem::directory_iterator{ root_path( ), ec } ) {
			std::error_code file_ec;
			if ( !entry.is_regular_file( file_ec ) || entry.path( ).extension( ) != ".mr" )
				continue;
			stamp += L'|' + entry.path( ).filename( ).native( ) + L':' + std::to_wstring( entry.file_size( file_ec ) ) + L':' +
			         std::to_wstring( entry.last_write_time( file_ec ).time_since_epoch( ).count( ) );
			files.emplace_back( entry.path( ) );
		}
		const std::size_t hash = std::hash< std::wstring >{ }( stamp );
		if ( only_if_changed && hash == s_stamp )
			return;
		s_stamp = hash;

		s_clips.clear( );
		for ( const auto& path : files ) {
			clip_t c{ };
			if ( !read_clip( path, c ) ) {
				log( "skip unreadable %s", path.filename( ).string( ).c_str( ) );
				continue;
			}
			if ( !s_map.empty( ) && !c.map.empty( ) && c.map != s_map )
				continue;
			s_clips.emplace_back( std::move( c ) );
		}
		if ( selected_clip( ) >= static_cast< int >( s_clips.size( ) ) )
			selected_clip( ) = -1;
		if ( s_ed_index.load( ) >= static_cast< int >( s_clips.size( ) ) )
			s_ed_open = false;
		s_dirty = true;
	}

	/* ponytail: json write under the recorder lock, a long clip save stalls create_move; copy + write unlocked if it bites */
	bool save_frames( const std::vector< frame_t >& frames, const char* kind, std::string* saved_as = nullptr )
	{
		log( "save %s frames=%d map=%s", kind, static_cast< int >( frames.size( ) ), s_map.c_str( ) );
		if ( s_map.empty( ) ) {
			movement_add_window( 0, "no map yet, rejoin to save" );
			return false;
		}
		if ( frames.size( ) < 2 ) {
			movement_add_window( 0, "nothing to save" );
			return false;
		}
		ensure_root( );

		std::time_t now = std::time( nullptr );
		std::tm tm{ };
		::localtime_s( &tm, &now );
		char date[ 32 ]{ };
		std::strftime( date, sizeof( date ), "%Y-%m-%d_%H-%M-%S", &tm );

		clip_t c{ };
		c.map          = s_map;
		c.tickrate     = k_tickrate;
		c.display_name = s_map + " " + kind + " " + date;
		c.frames       = frames;
		const auto path = unique_clip_path( c.display_name );
		c.display_name  = path.stem( ).string( );
		c.filename      = path.filename( ).string( );

		if ( !write_clip( path, c ) ) {
			movement_add_window( 0, "couldn't write \"" + c.filename + "\"" );
			log( "save FAILED %s", c.filename.c_str( ) );
			return false;
		}
		movement_add_window( 0, "saved \"" + c.display_name + "\" " + std::to_string( c.frames.size( ) ) + " ticks" );
		log( "saved %s ticks=%d", c.filename.c_str( ), static_cast< int >( c.frames.size( ) ) );
		if ( saved_as )
			*saved_as = c.display_name;
		s_clips.emplace_back( std::move( c ) );
		selected_clip( ) = static_cast< int >( s_clips.size( ) ) - 1;
		s_dirty          = true;
		return true;
	}

	void drop_clip_session( )
	{
		if ( s_clip_active || !s_clip_session.empty( ) )
			s_dirty = true;
		s_clip_active = s_clip_rolled = false;
		s_clip_still  = 0;
		s_clip_session.clear( );
	}

	/* trailing still ticks cut; too short = a tap, dropped ( false ) */
	bool finish_clip( )
	{
		const std::size_t keep      = s_clip_session.size( ) - std::min( static_cast< std::size_t >( s_clip_still ), s_clip_session.size( ) );
		const std::size_t min_ticks = std::max< std::size_t >( 2, static_cast< std::size_t >( k_clip_min_seconds * k_tickrate ) );
		const bool kept             = keep >= min_ticks;
		if ( kept ) {
			buffered_t c{ };
			c.frames.assign( s_clip_session.begin( ), s_clip_session.begin( ) + static_cast< std::ptrdiff_t >( keep ) );
			c.rolled = s_clip_rolled;
			s_history.push_front( std::move( c ) );
			if ( s_history.size( ) > k_clip_history )
				s_history.pop_back( );
			int& picked = g_movement_recorder.m_clip_selected;
			if ( picked >= 0 && ++picked >= static_cast< int >( s_history.size( ) ) )
				picked = -1;
			log( "clip ticks=%d rolled=%d", static_cast< int >( keep ), s_clip_rolled ? 1 : 0 );
		}
		drop_clip_session( );
		s_dirty = true;
		return kept;
	}

	/* session starts on input from rest, ends after the stop delay; moving without a rest start never opens one */
	void clip_tick( const frame_t& f, const bool can_start, const bool still )
	{
		if ( s_clip_active && !s_clip_session.empty( ) ) {
			const frame_t& last = s_clip_session.back( );
			const float reach   = std::max( last.velocity.Length( ), f.velocity.Length( ) ) / k_tickrate * 1.5f + 32.f;
			if ( const float jump = f.position.DistanceTo( last.position ); jump > reach ) {
				log( "clip teleport %.1fu, session closed", jump );
				finish_clip( );
			}
		}
		if ( !s_clip_active ) {
			if ( !can_start )
				return;
			s_clip_active = true;
			s_clip_rolled = false;
			s_clip_still  = 0;
			s_clip_session.clear( );
		}
		s_clip_session.push_back( f );
		s_clip_still = still ? s_clip_still + 1 : 0;

		const std::size_t cap = static_cast< std::size_t >( std::clamp( GET_VARIABLE( g_variables.m_movement_rec_clip_max, float ), 5.f, 300.f ) * k_tickrate );
		while ( s_clip_session.size( ) > cap ) {
			s_clip_session.pop_front( );
			s_clip_rolled = true;
		}
		const int stop_ticks =
			std::max( 1, static_cast< int >( std::lround( std::clamp( GET_VARIABLE( g_variables.m_movement_rec_clip_stop_delay, float ), 0.f, 2.f ) * k_tickrate ) ) );
		if ( s_clip_still >= stop_ticks )
			finish_clip( );
		s_dirty = true;
	}

	void save_buffered( const std::size_t index )
	{
		if ( index >= s_history.size( ) )
			return;
		auto& c = s_history[ index ];
		if ( !c.saved_as.empty( ) ) {
			movement_add_window( 0, "already saved as \"" + c.saved_as + "\"" );
			return;
		}
		if ( c.rolled )
			movement_add_window( 0, "clip hit max length, starts moving: replay may drift" );
		std::string name;
		if ( save_frames( c.frames, "Clip", &name ) )
			c.saved_as = name;
		s_dirty = true;
	}

	void save_clip( )
	{
		if ( s_clip_active && !finish_clip( ) ) {
			movement_add_window( 0, "clip too short" );
			return;
		}
		if ( s_history.empty( ) ) {
			movement_add_window( 0, "clip buffer empty" );
			return;
		}
		save_buffered( 0 );
	}

	void clear_history( )
	{
		if ( !s_history.empty( ) )
			s_dirty = true;
		s_history.clear( );
		g_movement_recorder.m_clip_selected = -1;
	}

	void delete_clip( const std::size_t index )
	{
		if ( index >= s_clips.size( ) )
			return;
		std::error_code ec;
		std::filesystem::remove( root_path( ) / s_clips[ index ].filename, ec );
		s_clips.erase( s_clips.begin( ) + static_cast< std::ptrdiff_t >( index ) );
		if ( selected_clip( ) >= static_cast< int >( s_clips.size( ) ) )
			selected_clip( ) = -1;
		const int ed = s_ed_index.load( );
		if ( ed == static_cast< int >( index ) )
			s_ed_open = false;
		else if ( ed > static_cast< int >( index ) )
			s_ed_index = ed - 1;
		s_dirty = true;
	}

	bool rename_clip( const std::size_t index, const std::string& new_name )
	{
		if ( index >= s_clips.size( ) )
			return false;
		auto& clip               = s_clips[ index ];
		std::string display_name = sanitize_clip_name( new_name );
		if ( display_name.empty( ) )
			display_name = clip.display_name.empty( ) ? "Clip" : clip.display_name;

		const auto old_path = root_path( ) / clip.filename;
		auto new_path       = root_path( ) / ( display_name + ".mr" );
		if ( new_path != old_path && std::filesystem::exists( new_path ) )
			new_path = unique_clip_path( display_name );
		/* rename failed = keep the old name, the edit write goes there */
		if ( new_path != old_path ) {
			std::error_code ec, exists_ec;
			std::filesystem::rename( old_path, new_path, ec );
			if ( ec && std::filesystem::exists( old_path, exists_ec ) ) {
				movement_add_window( 0, "couldn't rename \"" + clip.filename + "\"" );
				return false;
			}
		}
		clip.display_name = display_name;
		clip.filename     = display_name + ".mr";
		return true;
	}

	void apply_editor( const req_t& r )
	{
		if ( r.index >= s_clips.size( ) || s_clips[ r.index ].frames.empty( ) )
			return;
		auto& clip                     = s_clips[ r.index ];
		const std::string old_filename = clip.filename;
		const int max_frame            = static_cast< int >( clip.frames.size( ) ) - 1;
		int ts = std::clamp( r.ts, 0, max_frame ), te = std::clamp( r.te, 0, max_frame );
		if ( ts > te )
			std::swap( ts, te );
		if ( ts > 0 || te < max_frame )
			clip.frames = std::vector< frame_t >( clip.frames.begin( ) + ts, clip.frames.begin( ) + te + 1 );

		rename_clip( r.index, r.name );
		s_ed_open = false;
		s_dirty   = true;
		if ( !write_clip( root_path( ) / s_clips[ r.index ].filename, s_clips[ r.index ] ) ) {
			movement_add_window( 0, "couldn't write \"" + s_clips[ r.index ].filename + "\"" );
			return;
		}
		movement_add_window( 0, "edited \"" + old_filename + "\" to \"" + s_clips[ r.index ].filename + "\"" );
	}

	/* ---- playback ---- */
	float yaw_offset( const std::size_t idx )
	{
		const int mode = GET_VARIABLE( g_variables.m_movement_rec_yaw, int );
		if ( mode <= 0 || s_play_frames.empty( ) )
			return 0.f;
		const float n = static_cast< float >( s_play_frames.size( ) - 1 );
		const float m = std::clamp( GET_VARIABLE( g_variables.m_movement_rec_smooth_end, float ) * k_tickrate, 0.f, n );
		const float i = std::min( static_cast< float >( idx ), n );
		if ( mode == 4 ) {
			const float s = GET_VARIABLE( g_variables.m_movement_rec_spin_speed, float ) / k_tickrate;
			const float e = n - m;
			if ( m < 1.f || i <= e )
				return s * i;
			const float d = i - e;
			return s * ( e + d - d * d / ( 2.f * m ) );
		}
		const float base = mode == 1 ? 90.f : mode == 2 ? -90.f : 180.f;
		return m < 1.f ? base : base * smoothstep01( ( n - i ) / m );
	}

	/* smooth start: blend from the view at play press to the route camera */
	Vector3D camera_at( const std::size_t idx, const float now )
	{
		const frame_t& f = s_play_frames[ std::min( idx, s_play_frames.size( ) - 1 ) ];
		const float dur  = GET_VARIABLE( g_variables.m_movement_rec_smooth_start, float );
		const float w    = dur > 0.01f ? smoothstep01( ( now - s_smooth_t0 ) / dur ) : 1.f;
		if ( w >= 1.f )
			return Vector3D( f.view_pitch, std::remainder( f.view_yaw + yaw_offset( idx ), 360.f ), 0.f );
		const float pitch = s_smooth_from.x + ( f.view_pitch - s_smooth_from.x ) * w;
		const float yaw   = s_smooth_from.y + std::remainder( f.view_yaw - s_smooth_from.y, 360.f ) * w + yaw_offset( idx ) * w;
		return Vector3D( pitch, std::remainder( yaw, 360.f ), 0.f );
	}

	Vector3D engine_view( )
	{
		if ( Interfaces::pCSGOInput )
			if ( const Vector3D* view = Interfaces::pCSGOInput->GetViewAngles( ) )
				return *view;
		return { };
	}

	void force_stop( const bool keep_played = false )
	{
		const bool was_playing   = s_playing;
		const std::size_t played = s_play_idx;
		if ( was_playing )
			log( "end idx=%d/%d drift max=%.3f first>1u=%d take=%d", static_cast< int >( played ), static_cast< int >( s_play_frames.size( ) ), s_play_max_drift,
			     s_play_drift_tick, keep_played ? 1 : 0 );
		s_playing = s_wish = false;
		s_play_idx         = 0;
		s_approach_ticks   = 0;
		s_plan             = { };

		/* take over: keep the ticks really sent and go on recording, clipper session too */
		if ( keep_played && was_playing && !s_play_capture.empty( ) ) {
			s_rec_frames = s_play_capture;
			s_recording  = true;
			if ( GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) ) {
				s_clip_session.assign( s_play_capture.begin( ), s_play_capture.end( ) );
				s_clip_active = true;
				s_clip_rolled = false;
				s_clip_still  = 0;
			}
			movement_add_window( 0, "took over at tick " + std::to_string( s_play_capture.size( ) ) + ", recording" );
		}
		s_play_capture.clear( );
		s_dirty = true;
	}

	/* finished clips survive death / round reset, only the session in progress goes */
	void reset_all( )
	{
		force_stop( );
		s_recording = false;
		drop_clip_session( );
	}

	/* true = holding it ( or the same slot, all a slot command can pick ); false = slot command sent */
	bool select_weapon( const frame_t& frame )
	{
		if ( frame.weapon_slot < 0 )
			return true;
		const int held = active_def( );
		if ( held == frame.weapon_def || def_slot( held ) == frame.weapon_slot )
			return true;
		const float now = n_practice::now( );
		if ( now - s_weapon_cmd_time > 0.3f || now < s_weapon_cmd_time ) {
			s_weapon_cmd_time = now;
			g_interfaces.m_engine_client->client_cmd_unrestricted( ( "slot" + std::to_string( frame.weapon_slot ) ).c_str( ) );
			log( "weapon slot%d for def %d ( holding %d )", frame.weapon_slot, frame.weapon_def, held );
		}
		return false;
	}

	bool play_clip( const std::size_t index )
	{
		if ( index >= s_clips.size( ) )
			return false;
		const clip_t& c = s_clips[ index ];
		if ( c.frames.empty( ) )
			return false;
		if ( !playable( c ) ) {
			movement_add_window( 0, "\"" + c.display_name + "\" is " + std::to_string( c.tickrate ) + " tick, server is " + std::to_string( k_tickrate ) );
			return false;
		}
		if ( !s_pre.valid || s_pre.origin.DistanceTo( c.frames[ 0 ].position ) >= k_start_radius )
			return false;

		s_play_frames    = c.frames;
		s_active_name    = c.display_name;
		selected_clip( ) = static_cast< int >( index );
		s_wish           = true;
		s_approach_ticks = 0;
		s_smooth_t0      = n_practice::now( );
		s_play_max_drift = 0.f;
		s_play_drift_tick = -1;
		s_play_capture.clear( );
		s_play_capture.reserve( c.frames.size( ) );
		s_smooth_from = s_lock_view = engine_view( );

		if ( const frame_t& f0 = c.frames[ 0 ]; f0.has_velocity && f0.velocity.Length( ) >= 1.f )
			movement_add_window( 0, "\"" + c.display_name + "\" starts moving: replay may drift" );

		log( "play %s ticks=%d dist=%.2f yaw=%d in=%.2f out=%.2f maxspeed=%.1f quantize=%.0f", c.filename.c_str( ), static_cast< int >( c.frames.size( ) ),
		     s_pre.origin.DistanceTo( c.frames[ 0 ].position ), GET_VARIABLE( g_variables.m_movement_rec_yaw, int ),
		     GET_VARIABLE( g_variables.m_movement_rec_smooth_start, float ), GET_VARIABLE( g_variables.m_movement_rec_smooth_end, float ), s_pre.max_speed,
		     n_practice::convar_float( "sv_quantize_movement_input", -1.f ) );
		s_dirty = true;
		return true;
	}

	/* first pass of a cmd: what the recorder does with it ( botox on_create_move up to the frame going out ) */
	/* bind edges -> the menu's request bits ( keys_blocked covers menu open ) */
	unsigned poll_keys( )
	{
		using namespace n_movement_recorder;
		static n_practice::edge_t edges[ 7 ];
		const std::pair< std::uint32_t, unsigned > binds[ 7 ] = {
			{ g_variables.m_movement_rec_keystartrecord, action_start_rec }, { g_variables.m_movement_rec_keystoprecord, action_stop_rec },
			{ g_variables.m_movement_rec_keysaveroute, action_save },        { g_variables.m_movement_rec_keystartplay, action_start_play },
			{ g_variables.m_movement_rec_keystopplay, action_stop_play },    { g_variables.m_movement_rec_keyclearrecord, action_clear },
			{ g_variables.m_movement_rec_keyclip, action_clip },
		};
		unsigned out = 0u;
		for ( int i = 0; i < 7; ++i )
			if ( edges[ i ].pressed( GET_VARIABLE( binds[ i ].first, key_bind_t ) ) )
				out |= binds[ i ].second;
		return out;
	}

	void tick( CUserCmd* cmd, const unsigned requests )
	{
		if ( requests )
			log( "actions 0x%x rec=%d frames=%d play=%d clipper=%d hist=%d", requests, s_recording ? 1 : 0, static_cast< int >( s_rec_frames.size( ) ),
			     owns_cmd( ) ? 1 : 0, GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) ? 1 : 0, static_cast< int >( s_history.size( ) ) );
		const bool start_rec  = requests & n_movement_recorder::action_start_rec;
		const bool stop_rec   = requests & n_movement_recorder::action_stop_rec;
		const bool save       = requests & n_movement_recorder::action_save;
		const bool start_play = requests & n_movement_recorder::action_start_play;
		const bool stop_play  = requests & n_movement_recorder::action_stop_play;
		const bool clear      = requests & n_movement_recorder::action_clear;
		const bool clip       = requests & n_movement_recorder::action_clip;

		s_user_mask_prev = s_user_mask;
		s_user_mask      = cmd->ButtonState.Value & ( IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT | IN_JUMP | IN_DUCK );
		/* fresh press only: still holding w from before play must not kill it */
		const bool user_moved = GET_VARIABLE( g_variables.m_movement_rec_stop_on_move, bool ) && ( s_user_mask & ~s_user_mask_prev ) != 0;

		s_plan = { };

		if ( ( stop_play || user_moved ) && owns_cmd( ) ) {
			log( "stop play idx=%d/%d moved=%d", static_cast< int >( s_play_idx ), static_cast< int >( s_play_frames.size( ) ), user_moved ? 1 : 0 );
			/* stop key: the played ticks become a recording; your move: the cmd is yours as the game built it */
			force_stop( !user_moved );
		}

		if ( start_rec && !owns_cmd( ) && !s_recording ) {
			s_rec_frames.clear( );
			s_recording = true;
			movement_add_window( 0, "recording" );
		}
		if ( stop_rec && s_recording ) {
			s_recording = false;
			movement_add_window( 0, "stopped recording, " + std::to_string( s_rec_frames.size( ) ) + " ticks" );
		}
		if ( clear && !s_recording && !owns_cmd( ) ) {
			s_rec_frames.clear( );
			movement_add_window( 0, "cleared route" );
		}
		if ( save ) {
			s_recording = false;
			save_frames( s_rec_frames, "Route" );
		}
		if ( clip ) {
			if ( GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) )
				save_clip( );
			else
				movement_add_window( 0, "clipper is off" );
		}

		if ( start_play && !s_recording && !owns_cmd( ) ) {
			const Vector3D& cur = s_pre.origin;
			std::size_t target  = static_cast< std::size_t >( -1 );
			const int picked    = selected_clip( );
			if ( picked >= 0 && picked < static_cast< int >( s_clips.size( ) ) && playable( s_clips[ picked ] ) &&
			     cur.DistanceTo( s_clips[ picked ].frames[ 0 ].position ) < k_start_radius )
				target = static_cast< std::size_t >( picked );
			else {
				float best = k_start_radius;
				for ( std::size_t i = 0; i < s_clips.size( ); ++i ) {
					if ( s_clips[ i ].frames.empty( ) )
						continue;
					const float d = cur.DistanceTo( s_clips[ i ].frames[ 0 ].position );
					if ( d < best && ( playable( s_clips[ i ] ) || target == static_cast< std::size_t >( -1 ) ) ) {
						target = i;
						best   = d;
					}
				}
			}
			if ( target != static_cast< std::size_t >( -1 ) )
				play_clip( target );
			else
				movement_add_window( 0, "no route start nearby" );
		}

		if ( s_wish && !s_play_frames.empty( ) ) {
			const frame_t& first = s_play_frames.front( );
			const Vector3D delta = first.position - s_pre.origin;
			const float dist     = s_pre.origin.DistanceTo( first.position );
			const float dist_2d  = len2d( delta );

			/* frame 0 fully ducked / standing: match it before go, mid duck can't be matched */
			bool duck    = ( first.buttons & IN_DUCK ) != 0;
			bool duck_ok = true;
			if ( first.has_duck && first.duck_amount >= 0.99f ) {
				duck    = true;
				duck_ok = s_pre.duck >= 0.99f;
			} else if ( first.has_duck && first.duck_amount <= 0.01f ) {
				duck    = false;
				duck_ok = s_pre.duck <= 0.01f;
			}

			const bool timed_out = static_cast< float >( ++s_approach_ticks ) > k_approach_give_up * k_tickrate;
			const bool exact     = dist_2d <= k_pos_close_eps && std::fabs( delta.z ) <= 1.f && s_pre.grounded && s_pre.velocity.Length( ) < 1.f && duck_ok;
			const bool at_start  = exact || ( timed_out && dist < 1.f );
			const bool weapon_ok = !GET_VARIABLE( g_variables.m_movement_rec_force_weapon, bool ) || select_weapon( first );

			if ( at_start && weapon_ok ) {
				s_wish         = false;
				s_playing      = true;
				s_play_idx     = 0;
				s_render_start = n_practice::now( );
				log( "start %s dist=%.3f v=%.2f duck=%.2f/%.2f approach=%d wpn=%d", exact ? "exact" : "INEXACT", dist, s_pre.velocity.Length( ), s_pre.duck,
				     first.duck_amount, s_approach_ticks, first.weapon_def );
			} else if ( timed_out && !at_start ) {
				log( "approach gave up dist=%.2f dz=%.2f v=%.2f duck_ok=%d", dist, delta.z, s_pre.velocity.Length( ), duck_ok ? 1 : 0 );
				movement_add_window( 0, "couldn't reach route start" );
				force_stop( );
			} else {
				s_plan.kind = plan_approach;
				s_plan.duck = duck;
				if ( camera_locked( ) ) {
					s_plan.view        = true;
					s_plan.view_angles = camera_at( 0, n_practice::now( ) );
				}
				/* air: no steer, land first */
				if ( s_pre.grounded ) {
					n_approach::vars_t vars{ };
					vars.friction   = n_practice::convar_float( "sv_friction", 5.2f );
					vars.stop_speed = n_practice::convar_float( "sv_stopspeed", 80.f );
					vars.accelerate = n_practice::convar_float( "sv_accelerate", 5.5f );
					vars.surface    = s_pre.friction;
					s_plan.act      = n_approach::plan( vars, { delta.x, delta.y }, { s_pre.velocity.x, s_pre.velocity.y }, duck, s_plan.dir );
					s_plan.duck     = duck || ( s_plan.act.sign != 0 && s_plan.act.mode == n_approach::mode_duck );
				}
				log( "approach t=%d d=%.3f dz=%.2f v=%.2f ground=%d key=%d/%d", s_approach_ticks, dist_2d, delta.z, len2d( s_pre.velocity ), s_pre.grounded ? 1 : 0,
				     s_plan.act.sign, s_plan.act.mode );
			}
		}

		if ( s_playing ) {
			if ( s_play_idx >= s_play_frames.size( ) ) {
				log( "done ticks=%d", static_cast< int >( s_play_frames.size( ) ) );
				force_stop( );
			} else {
				if ( GET_VARIABLE( g_variables.m_movement_rec_force_weapon, bool ) )
					select_weapon( s_play_frames[ s_play_idx ] );
				s_plan.kind  = plan_replay;
				s_plan.frame = s_play_idx;
				++s_play_idx;
				s_step_realtime = n_practice::now( );
			}
		}
	}

	/* every pass: the game rebuilt the cmd from your input, put the decision back on */
	void apply( CUserCmd* cmd )
	{
		CBaseUserCmdPB* base = cmd->Base( );
		if ( s_plan.kind == plan_replay && s_plan.frame < s_play_frames.size( ) ) {
			replay_frame( cmd, s_play_frames[ s_plan.frame ] );
			return;
		}
		if ( s_plan.kind != plan_approach )
			return;

		/* whole keys ( sv_quantize_movement_input rounds analog move ), the sent yaw points them at the start;
		   subtick steps out so no yaw delta turns the key mid tick */
		const int sign = s_plan.act.sign;
		if ( s_plan.view || sign != 0 ) {
			const Vector3D* cur = cmd->GetViewAngles( );
			Vector3D view       = s_plan.view ? s_plan.view_angles : cur ? *cur : engine_view( );
			if ( sign != 0 )
				view.y = std::atan2( s_plan.dir.y, s_plan.dir.x ) * 180.f / 3.14159265358979323846f;
			set_view( cmd, view );
		}
		base->MouseDX = base->MouseDY = 0;
		base->SubtickMoves.nCurrentSize = 0;

		for ( const std::uint64_t button : { IN_JUMP, IN_DUCK, IN_FORWARD, IN_BACK, IN_MOVELEFT, IN_MOVERIGHT, IN_SPRINT } )
			cmd->SetButton( button, false );
		if ( s_plan.duck )
			cmd->SetButton( IN_DUCK, true );
		if ( sign != 0 && s_plan.act.mode == n_approach::mode_walk )
			cmd->SetButton( IN_SPRINT, true );
		cmd->SetMove( static_cast< float >( sign ), 0.f );
		base->UpMove = 0.f;
	}

	bool move_input( CUserCmd* cmd )
	{
		const CBaseUserCmdPB* base = cmd->Base( );
		return std::fabs( base->ForwardMove ) > 0.01f || std::fabs( base->SideMove ) > 0.01f || std::fabs( base->UpMove ) > 0.01f ||
		       ( cmd->ButtonState.Value & ( IN_JUMP | IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT ) ) != 0;
	}

	/* clipper: under 1 u/s at the start of this cmd on ground ( ladder / noclip too when only ending ) */
	bool at_rest( const bool ground_only )
	{
		const bool hang = s_pre.move_type == MOVETYPE_LADDER || s_pre.move_type == MOVETYPE_NOCLIP;
		return ( s_pre.grounded || ( !ground_only && hang ) ) && s_pre.velocity.Length( ) < 1.f;
	}

	/* last pass wins: a later pass of the same cmd overwrites the frame */
	template< class C >
	void put( C& frames, const frame_t& f, const bool fresh )
	{
		if ( !fresh && !frames.empty( ) && frames.back( ).cmd == f.cmd )
			frames.back( ) = f;
		else if ( fresh )
			frames.push_back( f );
	}

	void record( CUserCmd* cmd, const bool fresh )
	{
		const frame_t f = make_frame( cmd, s_pre );

		/* frame idx - 1 went out this cmd: its recorded start pos vs ours = desync */
		if ( s_playing && s_plan.kind == plan_replay ) {
			put( s_play_capture, f, fresh );
			if ( fresh ) {
				const std::size_t idx = s_plan.frame;
				const float drift     = f.position.DistanceTo( s_play_frames[ idx ].position );
				s_play_max_drift      = std::max( s_play_max_drift, drift );
				if ( drift > 1.f && s_play_drift_tick < 0 ) {
					s_play_drift_tick = static_cast< int >( idx );
					log( "desync tick=%d/%d drift=%.3f v=%.1f rec_v=%.1f", s_play_drift_tick, static_cast< int >( s_play_frames.size( ) ), drift,
					     s_pre.velocity.Length( ), s_play_frames[ idx ].velocity.Length( ) );
					movement_add_window( 0, "replay desynced at tick " + std::to_string( idx ) );
				}
			}
		}

		/* approach / playback ticks are not yours; take over hands the played ticks to the session */
		if ( !GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) || owns_cmd( ) )
			drop_clip_session( );
		else if ( fresh ) {
			const bool input = move_input( cmd );
			clip_tick( f, input && at_rest( true ), !input && at_rest( false ) );
		} else
			put( s_clip_session, f, false );

		if ( s_recording )
			put( s_rec_frames, f, fresh );
	}

	void sync_menu( )
	{
		auto& mr         = g_movement_recorder;
		mr.m_clip_active = s_clip_active;
		mr.m_editor_open = s_ed_open;
		if ( !s_dirty )
			return;
		s_dirty          = false;
		mr.m_current_map = s_map;
		mr.m_clips.resize( s_clips.size( ) );
		for ( std::size_t i = 0; i < s_clips.size( ); ++i ) {
			mr.m_clips[ i ].frames.resize( s_clips[ i ].frames.size( ) );
			mr.m_clips[ i ].tickrate = s_clips[ i ].tickrate;
			mr.m_clips[ i ].name     = s_clips[ i ].label( );
		}
		mr.m_clip_history.resize( s_history.size( ) );
		for ( std::size_t i = 0; i < s_history.size( ); ++i ) {
			mr.m_clip_history[ i ].frames.resize( s_history[ i ].frames.size( ) );
			mr.m_clip_history[ i ].rolled   = s_history[ i ].rolled;
			mr.m_clip_history[ i ].saved_as = s_history[ i ].saved_as;
		}
		if ( mr.m_selected_clip >= static_cast< int >( s_clips.size( ) ) )
			mr.m_selected_clip = -1;
		if ( mr.m_clip_selected >= static_cast< int >( s_history.size( ) ) )
			mr.m_clip_selected = -1;
	}

	void run_requests( )
	{
		std::vector< req_t > reqs;
		{
			std::scoped_lock lock( s_req_mutex );
			reqs.swap( s_reqs );
		}
		for ( const req_t& r : reqs ) {
			switch ( r.kind ) {
			case req_refresh: refresh_clips( false ); break;
			case req_delete: delete_clip( r.index ); break;
			case req_save_buffered: save_buffered( r.index ); break;
			case req_clear_history: clear_history( ); break;
			case req_apply_editor: apply_editor( r ); break;
			default: break;
			}
		}
	}

	/* ---- world drawing ( game thread queues, render thread draws ) ---- */
	void floor_disc( const Vector3D& center, const float radius, const unsigned int ring_col, const float alpha = 1.f )
	{
		constexpr int seg = 64;
		std::vector< ImVec2 > points;
		points.reserve( seg );
		for ( int i = 0; i < seg; ++i ) {
			const float a = static_cast< float >( i ) / seg * 6.28318530718f;
			ImVec2 screen{ };
			if ( !n_practice::w2s( Vector3D( center.x + std::cos( a ) * radius, center.y + std::sin( a ) * radius, center.z + 1.f ), screen ) )
				return;
			points.push_back( screen );
		}
		n_practice::queue( [ points = std::move( points ), ring_col, alpha ]( ImDrawList* list ) {
			ImVec4 bg   = ImGui::GetStyleColorVec4( ImGuiCol_WindowBg );
			bg.w        = 0.5f * alpha;
			const int n = static_cast< int >( points.size( ) );
			list->AddConvexPolyFilled( points.data( ), n, ImGui::GetColorU32( bg ) );
			list->AddPolyline( points.data( ), n, ImColor( 50 / 255.f, 50 / 255.f, 50 / 255.f, alpha ), ImDrawFlags_Closed, 3.5f );
			list->AddPolyline( points.data( ), n, ring_col, ImDrawFlags_Closed, 1.5f );
		} );
	}

	/* frames [ begin, end ) as one draw; strip breaks where w2s fails */
	template< class C >
	void path( const C& frames, std::size_t begin, std::size_t end, const unsigned int col, const float th )
	{
		end = std::min( end, frames.size( ) );
		if ( begin + 1 >= end )
			return;
		std::vector< std::vector< ImVec2 > > strips( 1 );
		for ( std::size_t i = begin; i < end; ++i ) {
			ImVec2 s{ };
			if ( !n_practice::w2s( frames[ i ].position, s ) ) {
				if ( !strips.back( ).empty( ) )
					strips.emplace_back( );
				continue;
			}
			strips.back( ).push_back( s );
		}
		n_practice::queue( [ strips = std::move( strips ), col, th ]( ImDrawList* list ) {
			for ( const auto& s : strips )
				if ( s.size( ) >= 2 )
					list->AddPolyline( s.data( ), static_cast< int >( s.size( ) ), col, ImDrawFlags_None, th );
		} );
	}

	unsigned int rgba( const int r, const int g, const int b, const int a ) { return IM_COL32( r, g, b, a ); }

	unsigned int accent( const float alpha )
	{
		const c_color c = GET_VARIABLE( g_variables.m_accent, c_color );
		return IM_COL32( c[ 0 ], c[ 1 ], c[ 2 ], static_cast< int >( std::clamp( alpha, 0.f, 1.f ) * 255.f ) );
	}

	void render_path( const std::vector< frame_t >& frames, const float start_time )
	{
		if ( !GET_VARIABLE( g_variables.m_movement_rec_show_line, bool ) || frames.size( ) < 2 )
			return;
		const float progress = std::clamp( ( n_practice::now( ) - start_time ) * 4.f, 0.f, 1.f );
		const c_color acc    = GET_VARIABLE( g_variables.m_accent, c_color );
		const auto mix       = [ & ]( const int channel ) { return static_cast< int >( 255.f + ( acc[ channel ] - 255.f ) * progress ); };
		floor_disc( frames[ 0 ].position, k_start_radius * 0.45f, accent( 1.f ) );
		path( frames, 0, frames.size( ), rgba( mix( 0 ), mix( 1 ), mix( 2 ), static_cast< int >( 255.f * progress ) ), 0.5f );
	}

	void route_preview( const pre_t& me )
	{
		if ( s_clips.empty( ) )
			return;
		const float dt = 1.f / std::max( ImGui::GetIO( ).Framerate, 1.f );
		if ( s_point_progress.size( ) != s_clips.size( ) )
			s_point_progress.assign( s_clips.size( ), 1.f );

		const bool enter_down = n_practice::key_down( VK_RETURN );
		const bool enter      = s_enter_was && !enter_down && !s_ed_open && !n_practice::keys_blocked( );
		s_enter_was           = enter_down;

		const bool ed_open = s_ed_open.load( );
		const int ed_index = s_ed_index.load( );

		for ( std::size_t i = 0; i < s_clips.size( ); ++i ) {
			const clip_t& route = s_clips[ i ];
			if ( route.frames.empty( ) )
				continue;
			const frame_t& first      = route.frames[ 0 ];
			const Vector3D& start_pos = first.position;
			const float distance      = me.origin.DistanceTo( start_pos );
			if ( enter && distance < k_start_radius ) {
				selected_clip( ) = static_cast< int >( i );
				s_editor_req     = static_cast< int >( i );
				return;
			}

			/* editor open: kept ticks bright, trimmed ends faint */
			if ( ed_open && ed_index == static_cast< int >( i ) ) {
				const int last = static_cast< int >( route.frames.size( ) ) - 1;
				int ts = std::clamp( s_ed_ts.load( ), 0, last ), te = std::clamp( s_ed_te.load( ), 0, last );
				if ( ts > te )
					std::swap( ts, te );
				path( route.frames, 0, static_cast< std::size_t >( ts ) + 1, rgba( 255, 255, 255, 40 ), 1.f );
				path( route.frames, static_cast< std::size_t >( te ), route.frames.size( ), rgba( 255, 255, 255, 40 ), 1.f );
				path( route.frames, static_cast< std::size_t >( ts ), static_cast< std::size_t >( te ) + 1, accent( 1.f ), 1.5f );
				floor_disc( route.frames[ ts ].position, k_start_radius * 0.45f, accent( 1.f ) );
				ImVec2 end_screen{ };
				if ( n_practice::w2s( route.frames[ te ].position, end_screen ) ) {
					n_practice::dot( end_screen, 5.f, accent( 1.f ) );
					n_practice::panel( end_screen, "end" );
				}
				continue;
			}

			if ( distance < k_start_radius ) {
				Vector3D forward{ };
				n_practice::angle_vectors( Vector3D( first.view_pitch, first.view_yaw, 0.f ), &forward );
				ImVec2 aim{ };
				if ( n_practice::w2s( me.eye + forward * 100.f, aim ) ) {
					n_practice::dot( aim, 5.f, accent( 1.f ) );
					n_practice::panel( aim, "aim here" );
				}
			}

			float alpha_mul = 1.f;
			if ( distance > 900.f )
				alpha_mul = std::clamp( ( 1000.f - distance ) / 100.f, 0.f, 1.f );
			if ( alpha_mul <= 0.f )
				continue;

			if ( GET_VARIABLE( g_variables.m_movement_rec_preview_line, bool ) && distance < k_preview_line_dist ) {
				const float line_mul = std::clamp( ( k_preview_line_dist - distance ) / 50.f, 0.f, 1.f );
				path( route.frames, 0, route.frames.size( ), accent( 0.55f * line_mul ), 1.f );
			}

			ImVec2 screen{ };
			if ( !n_practice::w2s( start_pos, screen ) )
				continue;
			s_point_progress[ i ] += ( 1.f - s_point_progress[ i ] ) * std::clamp( dt * 5.f, 0.f, 1.f );
			floor_disc( start_pos, k_start_radius * 0.45f * s_point_progress[ i ], accent( alpha_mul ), alpha_mul );
			if ( !route.display_name.empty( ) )
				n_practice::panel( screen, route.label( ), { }, alpha_mul, true, 24.f );
		}
	}

	/* ---- render thread panels ---- */
	constexpr float k_panel_band = 25.f, k_panel_pad = 8.f;

	ImVec2 row_panel_size( ImFont* font, const char* title, const char* label, const char* value )
	{
		ImFont* bold        = g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ];
		const float label_w = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, label ).x;
		const float value_w = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, value ).x;
		const float title_w = bold ? bold->CalcTextSizeA( bold->FontSize, FLT_MAX, 0.f, title ).x : 0.f;
		return ImVec2( std::max( label_w + 22.f + value_w + k_panel_pad * 2.f, title_w + 40.f ), k_panel_band + k_panel_pad + font->FontSize + 2.f );
	}

	void row_panel_body( ImFont* font, const char* title, const char* label, const char* value, const float alpha )
	{
		n_practice::panel_chrome( title, alpha );
		ImGuiWindow* window = ImGui::GetCurrentWindow( );
		const float value_w = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, value ).x;
		const float row_y   = window->Pos.y + k_panel_band + 2.f;
		window->DrawList->AddText( font, font->FontSize, ImVec2( window->Pos.x + k_panel_pad, row_y ), ImColor( 0.63f, 0.63f, 0.63f, alpha ), label );
		window->DrawList->AddText( font, font->FontSize, ImVec2( window->Pos.x + window->Size.x - k_panel_pad - value_w, row_y ), ImColor( 1.f, 1.f, 1.f, alpha ),
		                           value );
	}

	int panel_flags( )
	{
		int flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize;
		if ( !g_menu.m_opened )
			flags |= ImGuiWindowFlags_NoMove;
		return flags;
	}

	void render_clipper_box( const hud_t& hud )
	{
		if ( !GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) || !GET_VARIABLE( g_variables.m_movement_rec_clipper_box, bool ) )
			return;
		const char* label = nullptr;
		char value[ 48 ]{ };
		if ( hud.playing ) {
			label = "playback";
			std::snprintf( value, sizeof( value ), "%.1f / %.1f s", hud.play_idx * k_interval, hud.play_size * k_interval );
		} else if ( hud.recording ) {
			label = "recording";
			std::snprintf( value, sizeof( value ), "%.1f s", hud.rec_ticks * k_interval );
		} else if ( hud.clip_active ) {
			label = "clipping";
			std::snprintf( value, sizeof( value ), "%.1f s", hud.clip_ticks * k_interval );
		} else if ( hud.has_last ) {
			label = "last clip";
			std::snprintf( value, sizeof( value ), "%.1f s%s", hud.last_clip * k_interval, hud.last_saved ? "  saved" : "" );
		} else
			return;

		ImFont* font = g_render.m_fonts[ e_font_names::font_name_verdana_11 ];
		if ( !font )
			return;
		ImGui::SetNextWindowPos( ImVec2( 24.f, 96.f ), ImGuiCond_FirstUseEver );
		ImGui::SetNextWindowSize( row_panel_size( font, "recorder", label, value ), ImGuiCond_Always );
		ImGui::Begin( "botox-recorder-clipper", nullptr, panel_flags( ) );
		row_panel_body( font, "recorder", label, value, 1.f );
		ImGui::End( );
	}

	void render_indicator( const hud_t& hud )
	{
		if ( !GET_VARIABLE( g_variables.m_movement_rec_render, bool ) )
			return;
		const float target = ( hud.recording || hud.playing || hud.wish ) ? 1.f : 0.f;
		s_indicator_alpha  = std::clamp( s_indicator_alpha + ( target - s_indicator_alpha ) * ( 1.f - std::exp( -k_indicator_lerp_k * ImGui::GetIO( ).DeltaTime ) ),
		                                 0.f, 1.f );
		if ( s_indicator_alpha <= 0.01f )
			return;

		const char* label = nullptr;
		char value[ 48 ]{ };
		if ( hud.recording ) {
			label = "recording";
			std::snprintf( value, sizeof( value ), "%zu ticks", hud.rec_ticks );
		} else {
			label = hud.wish ? "going to start" : "playback";
			std::snprintf( value, sizeof( value ), "%zu / %zu", hud.play_idx, hud.play_size );
		}

		ImFont* font = g_render.m_fonts[ e_font_names::font_name_verdana_11 ];
		if ( !font )
			return;
		constexpr float edge = 7.f;
		const ImVec2 size    = row_panel_size( font, "recorder", label, value );
		const ImVec2 display = ImGui::GetIO( ).DisplaySize;
		ImVec2 pos{ edge, edge };
		switch ( GET_VARIABLE( g_variables.m_movement_rec_position, int ) ) {
		case 1: pos = { edge, display.y - size.y - edge }; break;
		case 2: pos = { display.x - size.x - edge, display.y - size.y - edge }; break;
		default: break;
		}
		ImGui::PushStyleVar( ImGuiStyleVar_Alpha, s_indicator_alpha );
		ImGui::SetNextWindowPos( pos, ImGuiCond_Always );
		ImGui::SetNextWindowSize( size, ImGuiCond_Always );
		ImGui::Begin( "botox-recorder-timer", nullptr, panel_flags( ) | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs );
		row_panel_body( font, "recorder", label, value, s_indicator_alpha );
		ImGui::End( );
		ImGui::PopStyleVar( );
	}

	void render_editor( )
	{
		if ( const int req = s_editor_req.exchange( -1 ); req >= 0 ) {
			std::scoped_lock lock( rec_mutex( ) );
			if ( req < static_cast< int >( s_clips.size( ) ) && !s_clips[ req ].frames.empty( ) ) {
				s_ed_index       = req;
				s_ed_ts_local    = 0;
				s_ed_te_local    = static_cast< int >( s_clips[ req ].frames.size( ) ) - 1;
				s_ed_ignore_enter = true;
				std::memset( s_ed_name, 0, sizeof( s_ed_name ) );
				strncpy_s( s_ed_name, s_clips[ req ].display_name.c_str( ), sizeof( s_ed_name ) - 1 );
				s_ed_open = true;
			}
		}

		const bool esc_down = n_practice::key_down( VK_ESCAPE ), enter_down = n_practice::key_down( VK_RETURN );
		const bool esc = s_ed_esc_was && !esc_down, enter = s_ed_enter_was && !enter_down;
		s_ed_esc_was   = esc_down;
		s_ed_enter_was = enter_down;
		if ( !s_ed_open )
			return;

		if ( s_ed_ignore_enter ) {
			if ( !enter_down )
				s_ed_ignore_enter = false;
		} else if ( esc || ( enter && !ImGui::IsAnyItemActive( ) ) ) {
			s_ed_open = false;
			return;
		}

		int frames = 0, tickrate = k_tickrate;
		{
			std::scoped_lock lock( rec_mutex( ) );
			const int index = s_ed_index.load( );
			if ( index < 0 || index >= static_cast< int >( s_clips.size( ) ) || s_clips[ index ].frames.empty( ) ) {
				s_ed_open = false;
				return;
			}
			frames   = static_cast< int >( s_clips[ index ].frames.size( ) );
			tickrate = std::max( s_clips[ index ].tickrate, 1 );
		}

		const ImVec2 display = ImGui::GetIO( ).DisplaySize;
		const float tick     = static_cast< float >( tickrate );
		ImGui::SetNextWindowPos( ImVec2( display.x - 270.f, 20.f ), ImGuiCond_FirstUseEver );
		ImGui::SetNextWindowSizeConstraints( ImVec2( 250.f, 0.f ), ImVec2( 250.f, FLT_MAX ) );
		ImGui::Begin( "botox-recorder-editor", nullptr, panel_flags( ) | ImGuiWindowFlags_AlwaysAutoResize );
		{
			n_practice::panel_chrome( "edit route" );
			ImGui::SetCursorPosY( 30.f );
			const int max_frame = frames - 1;
			s_ed_ts_local       = std::clamp( s_ed_ts_local, 0, max_frame );
			s_ed_te_local       = std::clamp( s_ed_te_local, 0, max_frame );
			ImGui::TextDisabled( "%d ticks   %.1f s   %d tick", frames, frames / tick, tickrate );
			ImGui::InputText( "name##mr_editor", s_ed_name, sizeof( s_ed_name ) );
			ImGui::SliderInt( "start tick##mr_editor", &s_ed_ts_local, 0, max_frame, "%d" );
			ImGui::SliderInt( "end tick##mr_editor", &s_ed_te_local, 0, max_frame, "%d" );
			ImGui::TextDisabled( "kept %.1f s", static_cast< float >( std::abs( s_ed_te_local - s_ed_ts_local ) + 1 ) / tick );
			s_ed_ts = s_ed_ts_local;
			s_ed_te = s_ed_te_local;
			if ( ImGui::Button( "apply", ImVec2( -1.f, 15.f ) ) )
				post( { req_apply_editor, static_cast< std::size_t >( s_ed_index.load( ) ), s_ed_ts_local, s_ed_te_local, s_ed_name } );
			if ( ImGui::Button( "close", ImVec2( -1.f, 15.f ) ) )
				s_ed_open = false;
		}
		ImGui::End( );
	}

	std::string short_map( std::string map )
	{
		if ( const auto slash = map.find_last_of( "/\\" ); slash != std::string::npos )
			map = map.substr( slash + 1 );
		if ( const auto dot = map.find( '.' ); dot != std::string::npos )
			map = map.substr( 0, dot );
		return map;
	}
}

/* ---- menu_deps.h impl_t: menu ( render thread, often holding m_clips_mutex ) -> requests ---- */
void n_movement_recorder::impl_t::request( const e_action action ) { s_actions.fetch_or( action ); }
void n_movement_recorder::impl_t::refresh_clips( ) { post( { req_refresh } ); }
void n_movement_recorder::impl_t::open_clip_editor( const std::size_t index ) { s_editor_req = static_cast< int >( index ); }
void n_movement_recorder::impl_t::delete_clip( const std::size_t index ) { post( { req_delete, index } ); }
void n_movement_recorder::impl_t::save_buffered( const std::size_t index ) { post( { req_save_buffered, index } ); }
void n_movement_recorder::impl_t::clear_clip_history( ) { post( { req_clear_history } ); }
int n_movement_recorder::impl_t::server_tickrate( ) const { return k_tickrate; }

/* ---- module hooks ---- */

void n_practice::rec_create_move( CUserCmd* cmd )
{
	std::scoped_lock lock( rec_mutex( ) );
	run_requests( );

	if ( !GET_VARIABLE( g_variables.m_movement_rec, bool ) ) {
		if ( s_playing || s_wish || s_recording || s_clip_active )
			reset_all( );
		clear_history( );
		s_actions = 0u;
		sync_menu( );
		return;
	}

	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	const bool fresh           = cmd->CommandNumber != s_cmd;
	if ( fresh ) {
		s_cmd = cmd->CommandNumber;
		s_pre = capture( pawn );

		/* freeze time = can't move: moving means a missed round_freeze_end */
		if ( s_round_frozen && len2d( s_pre.velocity ) > 1.f ) {
			s_round_frozen = false;
			log( "unfrozen by movement" );
		}
		s_actions.fetch_or( poll_keys( ) );
	}

	if ( !s_pre.valid || !s_pre.alive || s_round_frozen ) {
		if ( s_playing || s_wish || s_recording || s_clip_active )
			reset_all( );
		/* a press here used to vanish without a word */
		if ( const unsigned dropped = s_actions.exchange( 0u ) ) {
			const char* why = !s_pre.valid ? "no player" : !s_pre.alive ? "you are dead" : "round frozen, move first";
			movement_add_window( 0, std::string( "recorder paused: " ) + why );
			log( "actions 0x%x dropped: %s", dropped, why );
		}
		sync_menu( );
		return;
	}

	if ( fresh )
		tick( cmd, s_actions.exchange( 0u ) );
	apply( cmd );
	record( cmd, fresh );
	sync_menu( );
}

/* fsn, game thread: the route camera per frame ( smooth at any fps ) via CCSGOInput::SetViewAngles */
void n_practice::rec_frame_stage( )
{
	if ( !GET_VARIABLE( g_variables.m_movement_rec, bool ) || !Interfaces::pCSGOInput )
		return;
	std::scoped_lock lock( rec_mutex( ) );
	if ( s_play_frames.empty( ) || ( !s_wish && !s_playing ) )
		return;

	const float now = n_practice::now( );
	Vector3D view{ };
	if ( !camera_locked( ) ) {
		if ( !s_wish || !GET_VARIABLE( g_variables.m_movement_rec_lockgoingtostart, bool ) )
			return;
		view = s_lock_view;
	} else if ( s_wish )
		view = camera_at( 0, now );
	else {
		if ( s_play_idx == 0 || s_play_idx >= s_play_frames.size( ) )
			return;
		/* idx - 1 went out last cmd, idx goes out next: lerp by real time */
		const Vector3D from = camera_at( s_play_idx - 1, now ), to = camera_at( s_play_idx, now );
		const float progress = std::clamp( ( now - s_step_realtime ) / k_interval, 0.f, 1.f );
		view = Vector3D( from.x + ( to.x - from.x ) * progress, wrap_180( from.y + wrap_180( to.y - from.y ) * progress ), 0.f );
	}
	Interfaces::pCSGOInput->SetViewAngles( view );
}

void n_practice::rec_paint( )
{
	std::scoped_lock lock( rec_mutex( ) );
	hud_t hud{ };
	hud.in_game = n_practice::in_game( );
	hud.enabled = GET_VARIABLE( g_variables.m_movement_rec, bool );

	if ( hud.in_game && hud.enabled ) {
		const float now = n_practice::now( );
		if ( !owns_cmd( ) && ( now - s_last_refresh > 5.f || now < s_last_refresh ) ) {
			s_last_refresh = now;
			refresh_clips( true );
		}

		const pre_t me = capture( n_practice::local_pawn( ) );
		if ( me.valid && me.alive ) {
			if ( owns_cmd( ) )
				render_path( s_play_frames, s_render_start );
			else if ( s_recording )
				render_path( s_rec_frames, -100.f );
			else
				route_preview( me );

			/* menu: picked clip buffer entry shown in the world */
			const int picked = g_movement_recorder.m_clip_selected;
			if ( g_menu.m_opened && picked >= 0 && picked < static_cast< int >( s_history.size( ) ) && !s_history[ picked ].frames.empty( ) ) {
				const auto& frames = s_history[ picked ].frames;
				path( frames, 0, frames.size( ), rgba( 255, 255, 255, 200 ), 1.5f );
				floor_disc( frames[ 0 ].position, k_start_radius * 0.45f, rgba( 255, 255, 255, 200 ) );
			}
		}
	}

	hud.recording   = s_recording;
	hud.playing     = s_playing;
	hud.wish        = s_wish;
	hud.clip_active = s_clip_active;
	hud.rec_ticks   = s_rec_frames.size( );
	hud.play_idx    = s_play_idx;
	hud.play_size   = s_play_frames.size( );
	hud.clip_ticks  = s_clip_session.size( ) - std::min( s_clip_session.size( ), static_cast< std::size_t >( s_clip_still ) );
	hud.has_last    = !s_history.empty( );
	if ( hud.has_last ) {
		hud.last_clip  = s_history.front( ).frames.size( );
		hud.last_saved = !s_history.front( ).saved_as.empty( );
	}
	sync_menu( );

	std::scoped_lock hud_lock( s_hud_mutex );
	s_hud = hud;
}

void n_practice::rec_render( )
{
	hud_t hud{ };
	{
		std::scoped_lock lock( s_hud_mutex );
		hud = s_hud;
	}
	if ( !hud.enabled || !hud.in_game ) {
		s_ed_open = false;
		return;
	}
	render_editor( );
	render_clipper_box( hud );
	render_indicator( hud );
}

void n_practice::rec_event( const char* name )
{
	const bool freeze = !std::strcmp( name, "round_start" ) || !std::strcmp( name, "round_prestart" ) || !std::strcmp( name, "round_end" );
	const bool thaw   = !std::strcmp( name, "round_freeze_end" );
	if ( !freeze && !thaw )
		return;
	std::scoped_lock lock( rec_mutex( ) );
	if ( s_round_frozen != freeze )
		log( "%s -> %s", name, freeze ? "frozen" : "thawed" );
	s_round_frozen = freeze;
	if ( freeze )
		reset_all( );
	sync_menu( );
}

/* level init ( map ) / shutdown ( "" ): map change = new route list, session dropped */
void n_practice::rec_level( const char* map )
{
	std::scoped_lock lock( rec_mutex( ) );
	const std::string level = short_map( map );
	reset_all( );
	clear_history( );
	s_rec_frames.clear( );
	s_round_frozen = false;
	s_ed_open      = false;
	s_cmd          = 0;
	selected_clip( ) = -1;
	if ( level == s_map && !level.empty( ) )
		return;
	s_map   = level;
	s_stamp = 0;
	s_clips.clear( );
	s_dirty = true;
	if ( !level.empty( ) ) {
		refresh_clips( false );
		movement_add_window( 0, "joined to: " + level );
		log( "map %s routes=%d", level.c_str( ), static_cast< int >( s_clips.size( ) ) );
	}
	sync_menu( );
}

void n_practice::rec_reset( )
{
	std::scoped_lock lock( rec_mutex( ) );
	reset_all( );
	sync_menu( );
}
