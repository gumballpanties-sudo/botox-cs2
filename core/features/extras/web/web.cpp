#include "../extras.h"
#include "../../../menu/websurf_math.h"
#include "../../../../valve/structs/c_user_cmd.h"
#include "web.h"
#include "webview2host.h"
#include "websurf_js.h"

#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

/* botox csgo hacks/web/websurface.cpp, Edge WebView2 engine only ( steam html surface fallback not ported ) */

namespace
{
	bool cfg_on( ) { return GET_VARIABLE( g_variables.m_web, bool ); }
	int cfg_res( ) { return GET_VARIABLE( g_variables.m_web_resolution, int ); }
	int cfg_aspect( ) { return GET_VARIABLE( g_variables.m_web_aspect, int ); }
	float cfg_scale( ) { return GET_VARIABLE( g_variables.m_web_scale, float ); }
	float cfg_round( ) { return GET_VARIABLE( g_variables.m_web_round, float ); }
	float cfg_volume( ) { return std::clamp( GET_VARIABLE( g_variables.m_web_volume, float ), 0.f, 1.f ); }
	int cfg_depth( ) { return GET_VARIABLE( g_variables.m_web_depth_mode, int ); }
	int cfg_back( ) { return GET_VARIABLE( g_variables.m_web_back_mode, int ); }
	bool cfg_panel( ) { return GET_VARIABLE( g_variables.m_web_panel, bool ); }
	bool cfg_panel_always( ) { return GET_VARIABLE( g_variables.m_web_panel_always, bool ); }
	bool cfg_click_only( ) { return GET_VARIABLE( g_variables.m_web_click_only, bool ); }
	bool cfg_vol_distance( ) { return GET_VARIABLE( g_variables.m_web_volume_distance, bool ); }
	int key_of( const key_bind_t& bind ) { return bind.m_key; }

	/* csgo fixed these on: yt embed rewrite was steam only, adblock + smooth quality always on */
	constexpr bool k_adblock = true;
	constexpr bool k_smooth  = true;

	std::uint64_t ms( ) { return GetTickCount64( ); }

	bool keys_blocked( ) { return g_menu.m_opened || !n_extras::game_focused( ); }
	bool menu_visible( ) { return g_menu.m_opened || g_menu.m_anim_progress > 0.f; }

	const char* k_ad_css = "ins.adsbygoogle,.adsbygoogle,[id^='google_ads'],[id^='div-gpt-ad'],iframe[src*='doubleclick'],"
	                       "iframe[src*='googlesyndication'],iframe[src*='adservice'],.ad-container,.ad-banner,.advertisement,"
	                       "[class*='sponsored-ad'],[data-ad-slot],ytd-promoted-video-renderer,ytd-display-ad-renderer,"
	                       "ytd-ad-slot-renderer,.ytp-ad-overlay-container,#player-ads,#masthead-ad,"
	                       "ytd-banner-promo-renderer,ytd-in-feed-ad-layout-renderer,ytd-companion-slot-renderer,"
	                       "ytd-statement-banner-renderer,ytd-merch-shelf-renderer,ytd-rich-item-renderer:has(ytd-ad-slot-renderer),"
	                       "ytd-rich-section-renderer:has(ytd-statement-banner-renderer),ytm-promoted-sparkles-web-renderer"
	                       "{display:none!important;visibility:hidden!important;height:0!important}";

	const char* k_ad_js = R"JS((function(){try{
if(window.__fpsAd)return;window.__fpsAd=1;
var YT=/(^|\.)youtube(-nocookie)?\.com$/.test(location.hostname);
if(YT){
  var AD=['adPlacements','playerAds','adSlots'];
  var prune=function(o){try{
    if(!o||typeof o!=='object')return o;
    var roots=[o,o.playerResponse];
    if(Array.isArray(o))o.forEach(function(x){if(x)roots.push(x,x.playerResponse);});
    roots.forEach(function(r){if(r&&typeof r==='object')AD.forEach(function(k){if(k in r)delete r[k];});});
    if(Array.isArray(o.entries))o.entries=o.entries.filter(function(e){try{return !e.command.reelWatchEndpoint.adClientParams.isAd;}catch(x){return true;}});
  }catch(e){}return o;};
  var hit=function(u){return /\/youtubei\/v1\/(player|next|get_watch|reel\/reel_watch_sequence)|\/playlist\?/.test(String(u||''));};
  var scrub=function(t){return typeof t==='string'?t.replace(/"adPlacements"/g,'"no_ads"').replace(/"adSlots"/g,'"no_ads"').replace(/"playerAds"/g,'"no_ads"'):t;};
  var jp=JSON.parse;JSON.parse=function(){return prune(jp.apply(this,arguments));};
  var f=window.fetch;
  if(f)window.fetch=function(input){
    var u=input&&input.url?input.url:input;
    var p=f.apply(this,arguments);
    if(!hit(u))return p;
    return p.then(function(r){return r.clone().text().then(function(t){
      return new Response(scrub(t),{status:r.status,statusText:r.statusText,headers:r.headers});
    },function(){return r;});});
  };
  var X=XMLHttpRequest.prototype,xo=X.open;
  X.open=function(m,u){this.__fpsU=u;return xo.apply(this,arguments);};
  ['responseText','response'].forEach(function(k){
    var d=Object.getOwnPropertyDescriptor(X,k);if(!d||!d.get)return;
    Object.defineProperty(X,k,{configurable:true,enumerable:d.enumerable,get:function(){
      var v=d.get.call(this);if(!hit(this.__fpsU))return v;
      if(typeof v==='string')return scrub(v);
      return prune(v);}});
  });
}
var css=document.createElement('style');css.id='__fpsAdCss';
css.textContent="%CSS%";
(document.head||document.documentElement).appendChild(css);
var sped=false;
if(YT)setInterval(function(){try{
  if(!document.getElementById('__fpsAdCss'))(document.head||document.documentElement).appendChild(css);
  var p=document.querySelector('.html5-video-player'),v=p&&p.querySelector('video');
  if(p)p.querySelectorAll('.ytp-ad-skip-button,.ytp-skip-ad-button,.ytp-ad-skip-button-modern,.ytp-ad-skip-button-container button,.ytp-ad-overlay-close-button').forEach(function(b){b.click();});
  if(p&&v&&p.classList.contains('ad-showing')){
    v.muted=true;v.playbackRate=16;sped=true;
    if(isFinite(v.duration)&&v.duration>0)v.currentTime=v.duration;
  }else if(sped&&v){v.playbackRate=1;sped=false;}
  document.querySelectorAll('ytd-enforcement-message-view-model').forEach(function(e){
    var d=e.closest('tp-yt-paper-dialog');(d||e).remove();
    var w=document.querySelector('video');if(w&&w.paused)w.play();});
}catch(e){}},250);
}catch(e){}})())JS";

	const std::string& ad_js( )
	{
		static std::string s;
		if ( s.empty( ) ) {
			std::string css;
			for ( const char* c = k_ad_css; *c; ++c ) {
				if ( *c == '"' || *c == '\\' )
					css += '\\';
				css += *c;
			}
			s = k_ad_js;
			s.replace( s.find( "%CSS%" ), 5, css );
		}
		return s;
	}

	const char* k_guard_js = "(function(){try{if(window.__fpsGuard)return;window.__fpsGuard=1;"
	                         "window.alert=function(){};window.confirm=function(){return true;};window.prompt=function(){return null;};"
	                         "window.open=function(u){try{if(u)location.href=u;}catch(e){}return null;};"
	                         "document.addEventListener('click',function(e){try{var t=e.target;"
	                         "var a=t&&t.closest&&t.closest('a[target]');if(a&&a.target!=='_self')a.target='_self';"
	                         "var f=t&&t.closest&&t.closest('input[type=file]');if(f)e.preventDefault();"
	                         "}catch(x){}},true);"
	                         "var pc=HTMLInputElement.prototype.click;HTMLInputElement.prototype.click=function(){"
	                         "if(this.type==='file')return;return pc.apply(this,arguments);};"
	                         "if(HTMLInputElement.prototype.showPicker)HTMLInputElement.prototype.showPicker=function(){};"
	                         "}catch(e){}})()";

	const char* k_media_log_js = R"JS((function(){try{
if(window.__fpsML)return;var L=window.__fpsML=[];
var sh=function(u){return String(u||'').replace(/^https?:\/\//,'').replace(/[?#].*$/,'').slice(0,44);};
var add=function(s){L.push(s);if(L.length>8)L.shift();};
document.addEventListener('loadstart',function(e){var t=e.target;
  if(t&&t.tagName==='VIDEO')add('L:'+sh(t.currentSrc||t.src)+(t.srcObject?'(obj)':''));},true);
document.addEventListener('error',function(e){var t=e.target;
  if(t&&t.tagName==='VIDEO'&&t.error)add('E'+t.error.code+':'+String(t.error.message||'').slice(0,48));},true);
}catch(e){}})())JS";

	const char* k_probe_tag = "__fpsprobe|";
	const char* k_probe_js  = "(function(){try{var M=window.MediaSource,t=function(c){return M&&M.isTypeSupported(c)?1:0;};"
	                          "var s='h264='+t('video/mp4; codecs=\"avc1.4d401f\"')"
	                          "+'|hevc='+t('video/mp4; codecs=\"hvc1.1.6.L93.B0\"')"
	                          "+'|vp9='+t('video/webm; codecs=\"vp9\"')"
	                          "+'|av1='+t('video/mp4; codecs=\"av01.0.05M.08\"')"
	                          "+'|mse='+(M?1:0)+'|host='+location.hostname;"
	                          "var t0=function(){var c=document.title;return /^__fps/.test(c)?(window.__fpsT0||''):(window.__fpsT0=c);};"
	                          "var o=t0();document.title='__fpsprobe|'+s;setTimeout(function(){document.title=o;},200);"
	                          "}catch(e){}})()";

	constexpr int k_media_tag = 1;
	const char* k_media_get_js = "(function(){try{" WS_MAINVIDEO_JS
	                             "var v=M();if(!v||!isFinite(v.currentTime)||!isFinite(v.duration))return null;return (v.paused?-1:1)*(v.currentTime+1);"
	                             "}catch(e){return null;}})()";

	constexpr const char* k_ad_hosts[] = {
		"doubleclick.net", "googlesyndication.com", "googleadservices.com", "adservice.google.com", "popads.net",
		"popcash.net",     "propellerads.com",      "onclickads.net",       "adnxs.com",
	};

	bool url_blocked( const char* url )
	{
		if ( !k_adblock || !url )
			return false;
		for ( const char* host : k_ad_hosts )
			if ( std::strstr( url, host ) )
				return true;
		return false;
	}

	/* engine thread of every browser, before each top level navigation */
	bool nav_filter( const char* url ) { return url_blocked( url ); }

	void volume_js( char* js, std::size_t n, float vol )
	{
		snprintf( js, n, "(function(){try{var v=%.3f;document.querySelectorAll('video,audio').forEach(function(e){e.volume=v;e.muted=(v<=0);});}catch(e){}})()",
		          vol );
	}

	/* ponytail: no latency comp, 2 s drift allowed before a seek */
	void media_sync_js( char* js, std::size_t n, float t, bool paused )
	{
		snprintf( js, n,
		          "(function(){try{" WS_MAINVIDEO_JS "var v=M(),t=%.2f,s=%d,p=document.getElementById('movie_player');if(!v)return;"
		          "if(Math.abs(v.currentTime-t)>2){if(p&&p.seekTo)p.seekTo(t,true);else v.currentTime=t;}"
		          "if(s&&!v.paused){if(p&&p.pauseVideo)p.pauseVideo();else v.pause();}"
		          "else if(!s&&v.paused){if(p&&p.playVideo)p.playVideo();var r=v.play();if(r&&r.catch)r.catch(function(){});}"
		          "}catch(e){}})()",
		          t, paused ? 1 : 0 );
	}

	/* ---- pixels: capture threads publish, render thread uploads. slot 0 = own screen, 1..k_peers = botox network ---- */
	constexpr int k_slots = 1 + wv2::k_peers;

	struct pixels_t {
		std::vector< std::uint8_t > m_in{ }, m_pixels{ };
		int m_w = 0, m_h = 0;
		bool m_dirty = false;
	};
	pixels_t s_pix[ k_slots ];
	std::mutex s_pix_lock;
	std::atomic< bool > s_pix_wanted{ true };
	std::atomic< long > s_paints{ 0 };

	void publish( const int slot, const std::uint8_t* bgra, const int w, const int h, const int pitch )
	{
		if ( slot < 0 || slot >= k_slots || !bgra || w <= 0 || h <= 0 || ( slot == 0 && !s_pix_wanted ) )
			return;
		pixels_t& p           = s_pix[ slot ];
		const std::size_t row = static_cast< std::size_t >( w ) * 4, bytes = row * static_cast< std::size_t >( h );
		try {
			if ( p.m_in.size( ) != bytes )
				p.m_in.resize( bytes );
		} catch ( const std::bad_alloc& ) {
			return;
		}
		if ( pitch == static_cast< int >( row ) )
			std::memcpy( p.m_in.data( ), bgra, bytes );
		else
			for ( int y = 0; y < h; ++y )
				std::memcpy( &p.m_in[ static_cast< std::size_t >( y ) * row ], bgra + static_cast< std::size_t >( y ) * pitch, row );

		std::scoped_lock lock( s_pix_lock );
		p.m_pixels.swap( p.m_in );
		p.m_w     = w;
		p.m_h     = h;
		p.m_dirty = true;
	}

	void own_sink( const std::uint8_t* bgra, int w, int h, int pitch )
	{
		s_paints.fetch_add( 1 );
		publish( 0, bgra, w, h, pitch );
	}

	void peer_sink( int slot, const std::uint8_t* bgra, int w, int h, int pitch ) { publish( slot, bgra, w, h, pitch ); }

	/* render thread only */
	struct texture_t {
		std::vector< std::uint8_t > m_out{ };
		int m_w = 0, m_h = 0;
		ID3D11Texture2D* m_tex        = nullptr;
		ID3D11ShaderResourceView* m_srv = nullptr;
		int m_tex_w = 0, m_tex_h = 0;
	};
	texture_t s_tex[ k_slots ];
	std::atomic< bool > s_free_tex[ k_slots ]{ };
	std::atomic< bool > s_have_tex{ false };
	std::atomic< int > s_tex_w{ 0 }, s_tex_h{ 0 };

	void release_texture( texture_t& t )
	{
		if ( t.m_srv )
			t.m_srv->Release( );
		if ( t.m_tex )
			t.m_tex->Release( );
		t.m_srv   = nullptr;
		t.m_tex   = nullptr;
		t.m_tex_w = t.m_tex_h = 0;
	}

	void free_slot_pixels( const int slot )
	{
		{
			std::scoped_lock lock( s_pix_lock );
			std::vector< std::uint8_t >( ).swap( s_pix[ slot ].m_pixels );
			s_pix[ slot ].m_w = s_pix[ slot ].m_h = 0;
			s_pix[ slot ].m_dirty                 = false;
		}
		std::vector< std::uint8_t >( ).swap( s_pix[ slot ].m_in );
		s_free_tex[ slot ] = true;
	}

	void upload( const int slot )
	{
		texture_t& t = s_tex[ slot ];
		if ( s_free_tex[ slot ].exchange( false ) ) {
			release_texture( t );
			std::vector< std::uint8_t >( ).swap( t.m_out );
			t.m_w = t.m_h = 0;
		}

		bool fresh = false;
		{
			std::scoped_lock lock( s_pix_lock );
			if ( s_pix[ slot ].m_dirty ) {
				t.m_out.swap( s_pix[ slot ].m_pixels );
				t.m_w                  = s_pix[ slot ].m_w;
				t.m_h                  = s_pix[ slot ].m_h;
				s_pix[ slot ].m_dirty  = false;
				fresh                  = true;
			}
		}
		if ( !fresh || t.m_w <= 0 || t.m_h <= 0 || t.m_out.size( ) < static_cast< std::size_t >( t.m_w ) * t.m_h * 4 )
			return;

		if ( !t.m_tex || t.m_tex_w != t.m_w || t.m_tex_h != t.m_h ) {
			release_texture( t );
			if ( !n_extras::create_texture( t.m_w, t.m_h, true, nullptr, 0, &t.m_tex, &t.m_srv ) ) {
				static bool s_logged = false;
				if ( !s_logged ) {
					s_logged = true;
					n_extras::log( "web: CreateTexture2D %dx%d failed", t.m_w, t.m_h );
				}
				return;
			}
			t.m_tex_w = t.m_w;
			t.m_tex_h = t.m_h;
			n_extras::log( "web: slot %d texture %dx%d", slot, t.m_w, t.m_h );
		}
		n_extras::upload_texture( t.m_tex, t.m_w, t.m_h, t.m_out.data( ), t.m_w * 4 );
	}

	/* ---- commands: menu / panel ( render thread ) and wndproc post, game thread drains ---- */
	enum ws_op_t : int {
		ws_nav, ws_back, ws_fwd, ws_reload, ws_mmove, ws_mdown, ws_mup, ws_rdown, ws_rup, ws_wheel,
		ws_keychar, ws_keydown, ws_keyup, ws_clearcache, ws_clearmem, ws_unplace,
	};
	struct ws_cmd_t {
		int m_op = 0, m_a = 0, m_b = 0;
		std::string m_s{ };
	};
	std::mutex s_cmd_lock;
	std::vector< ws_cmd_t > s_cmds;

	void post( const int op, const int a = 0, const int b = 0, const char* text = nullptr )
	{
		std::scoped_lock lock( s_cmd_lock );
		if ( s_cmds.size( ) < 512 )
			s_cmds.push_back( { op, a, b, text ? std::string( text ) : std::string( ) } );
	}

	/* ---- game thread state ---- */
	bool s_wv2 = false, s_wv2_tried = false, s_alive = false;
	int s_restarts = 0;
	char s_status[ 128 ] = "off";
	std::string s_cur_url, s_resume_url;
	char s_probe_line[ 256 ] = "";
	int s_mouse_x = 0, s_mouse_y = 0;
	constexpr int k_away = -1;

	std::atomic< bool > s_place_requested{ false };
	bool s_place_down = false, s_remove_down = false;
	bool s_mouse_down_world = false, s_r_down_world = false, s_ptr_on_page = false;

	WsVec3 s_view_origin, s_view_fwd;
	bool s_view_valid = false;

	struct geo_t {
		bool m_placed = false;
		WsVec3 m_pos, m_normal, m_right, m_up;
		bool m_vis[ 16 ];
		int m_vis_next = 0;
		void reset_vis( )
		{
			std::fill( std::begin( m_vis ), std::end( m_vis ), true );
			m_vis_next = 0;
		}
	};
	geo_t s_own{ };
	float s_dist_atten = 1.f;

	std::atomic< bool > s_cross_inside{ false };
	std::atomic< float > s_cross_u{ 0.5f }, s_cross_v{ 0.5f };
	std::atomic< bool > s_panel_has_tex{ false };

	unsigned s_share_seq = 0;
	std::string s_share_url;
	float s_share_time        = 0.f;
	bool s_share_paused       = false;
	std::uint64_t s_share_ms  = 0;

	void set_status( const char* text ) { strncpy_s( s_status, text, _TRUNCATE ); }

	void res( int& w, int& h ) { WsAspectRes( cfg_aspect( ), cfg_res( ), w, h ); }
	void world_dims( float& w, float& h ) { WsAspectDims( cfg_aspect( ), cfg_scale( ), w, h ); }

	void exec_js( const char* js )
	{
		if ( s_wv2 )
			wv2::ExecJs( js );
	}

	void apply_volume( )
	{
		if ( !s_alive )
			return;
		float vol = cfg_volume( );
		if ( cfg_vol_distance( ) )
			vol *= s_dist_atten;
		char js[ 256 ];
		volume_js( js, sizeof( js ), vol );
		exec_js( js );
	}

	void navigate( const std::string& typed )
	{
		const std::string url = WsNormalizeUrl( typed );
		if ( s_alive && !url.empty( ) )
			wv2::Navigate( url.c_str( ) );
	}

	void mouse_px( const int x, const int y )
	{
		s_mouse_x = x;
		s_mouse_y = y;
		if ( s_wv2 )
			wv2::MouseInput( wv2::M_MOVE, x, y );
	}

	void mouse_at( const float u, const float v )
	{
		if ( !s_alive )
			return;
		int rw, rh;
		res( rw, rh );
		mouse_px( static_cast< int >( u * static_cast< float >( rw ) ), static_cast< int >( v * static_cast< float >( rh ) ) );
	}

	void mouse_park( )
	{
		if ( s_alive )
			mouse_px( k_away, k_away );
	}

	void mouse_button( const bool down )
	{
		if ( s_alive )
			wv2::MouseInput( down ? wv2::M_LDOWN : wv2::M_LUP, s_mouse_x, s_mouse_y );
	}

	void mouse_right( const bool down )
	{
		if ( s_alive )
			wv2::MouseInput( down ? wv2::M_RDOWN : wv2::M_RUP, s_mouse_x, s_mouse_y );
	}

	int key_mods( )
	{
		return ( ( GetAsyncKeyState( VK_MENU ) & 0x8000 ) ? wv2::KMOD_ALT : 0 ) | ( ( GetAsyncKeyState( VK_CONTROL ) & 0x8000 ) ? wv2::KMOD_CTRL : 0 ) |
		       ( ( GetAsyncKeyState( VK_SHIFT ) & 0x8000 ) ? wv2::KMOD_SHIFT : 0 );
	}

	void unplace( )
	{
		if ( s_own.m_placed )
			exec_js( k_wsPauseJs );
		s_own.m_placed = false;
	}

	void wv2_drop( const bool retry )
	{
		const std::uint64_t t0 = ms( );
		wv2::Stop( );
		n_extras::log( "web: WebView2 stopped in %llu ms", ms( ) - t0 );
		free_slot_pixels( 0 );
		s_wv2       = false;
		s_alive     = false;
		s_wv2_tried = !retry;
	}

	void wv2_try_start( )
	{
		s_wv2_tried   = true;
		char ver[ 64 ] = "";
		if ( !wv2::RuntimeVersion( ver, sizeof( ver ) ) ) {
			set_status( "Edge WebView2 runtime not installed" );
			n_extras::log( "web: Edge WebView2 runtime not found ( GetAvailableCoreWebView2BrowserVersionString failed )" );
			return;
		}
		int rw, rh;
		res( rw, rh );
		if ( !wv2::Start( rw, rh, &own_sink, &nav_filter ) ) {
			set_status( "WebView2 engine thread did not start" );
			n_extras::log( "web: WebView2 engine thread did not start" );
			return;
		}
		s_wv2   = true;
		s_paints = 0;
		set_status( "starting Edge WebView2..." );
		n_extras::log( "web: Edge WebView2 runtime %s, starting %dx%d", ver, rw, rh );
	}

	void on_url( const std::string& url )
	{
		if ( url.compare( 0, 4, "http" ) )
			return;
		s_cur_url = url;
		if ( s_own.m_placed && s_cur_url != s_share_url ) {
			s_share_url = s_cur_url;
			++s_share_seq;
			s_share_ms = 0;
		}
	}

	void on_title( const std::string& title )
	{
		if ( title == k_wsEndedTag ) {
			if ( GET_VARIABLE( g_variables.m_web_auto_remove, bool ) && s_own.m_placed ) {
				n_extras::log( "web: video ended -- auto remove" );
				++s_share_seq;
				unplace( );
			}
			return;
		}
		if ( title.compare( 0, std::strlen( k_probe_tag ), k_probe_tag ) )
			return;
		snprintf( s_probe_line, sizeof( s_probe_line ), "%s", title.c_str( ) + std::strlen( k_probe_tag ) );
		n_extras::log( "web: probe %s", s_probe_line );
	}

	void pump( )
	{
		static bool s_frame_logged = false;
		if ( !s_frame_logged && s_paints > 0 ) {
			s_frame_logged = true;
			n_extras::log( "web: first WebView2 frame -- %s", wv2::Diag( ).c_str( ) );
		}

		wv2::Event e;
		while ( wv2::PollEvent( e ) ) {
			switch ( e.type ) {
			case wv2::EV_READY:
				s_alive = true;
				set_status( "ready" );
				n_extras::log( "web: WebView2 ready ( environment + controller + window capture up )" );
				wv2::AddStartScript( k_guard_js );
				wv2::AddStartScript( k_media_log_js );
				wv2::AddStartScript( k_wsEndedJs );
				if ( k_adblock )
					wv2::AddStartScript( ad_js( ).c_str( ) );
				if ( k_smooth )
					wv2::AddStartScript( k_wsSmoothJs );
				navigate( s_resume_url.empty( ) ? GET_VARIABLE( g_variables.m_web_url, std::string ) : s_resume_url );
				s_resume_url.clear( );
				break;
			case wv2::EV_FAILED:
				n_extras::log( "web: WebView2 failed: %s", e.a.c_str( ) );
				wv2_drop( false );
				set_status( ( "Edge WebView2 failed: " + e.a ).substr( 0, 120 ).c_str( ) );
				return;
			case wv2::EV_CRASHED:
				n_extras::log( "web: WebView2 %s -- %s", e.a.c_str( ), s_restarts < 3 ? "restarting" : "giving up" );
				wv2_drop( ++s_restarts <= 3 );
				return;
			case wv2::EV_CLEARED:
				s_resume_url = s_cur_url;
				n_extras::log( "web: cleared all browsing data (%s) -- fresh browser", e.a.c_str( ) );
				wv2_drop( true );
				set_status( "cleared -- cookies, cache, history" );
				return;
			case wv2::EV_URL: on_url( e.a ); break;
			case wv2::EV_FINISHED:
				if ( !e.n )
					n_extras::log( "web: load failed %.160s (%s)", e.a.c_str( ), e.b.c_str( ) );
				apply_volume( );
				if ( !s_probe_line[ 0 ] )
					exec_js( k_probe_js );
				break;
			case wv2::EV_TITLE: on_title( e.a ); break;
			case wv2::EV_JS: {
				if ( e.n != k_media_tag )
					break;
				const double v = std::strtod( e.a.c_str( ), nullptr );
				if ( !std::isfinite( v ) || std::fabs( v ) < 1.0 )
					break;
				s_share_paused = v < 0.0;
				s_share_time   = static_cast< float >( std::fabs( v ) - 1.0 );
				s_share_ms     = ms( );
				break;
			}
			default: break;
			}
		}
	}

	void drain_commands( )
	{
		std::vector< ws_cmd_t > cmds;
		{
			std::scoped_lock lock( s_cmd_lock );
			cmds.swap( s_cmds );
		}
		for ( const ws_cmd_t& c : cmds ) {
			if ( c.m_op == ws_unplace ) {
				if ( s_own.m_placed )
					++s_share_seq;
				unplace( );
				continue;
			}
			if ( !s_alive )
				continue;
			switch ( c.m_op ) {
			case ws_nav:
				navigate( c.m_s );
				s_share_url = WsNormalizeUrl( c.m_s );
				++s_share_seq;
				s_share_ms = 0;
				break;
			case ws_back: wv2::Back( ); break;
			case ws_fwd: wv2::Forward( ); break;
			case ws_reload: wv2::Reload( ); break;
			case ws_mmove: mouse_px( c.m_a, c.m_b ); break;
			case ws_mdown: mouse_button( true ); break;
			case ws_mup: mouse_button( false ); break;
			case ws_rdown: mouse_right( true ); break;
			case ws_rup: mouse_right( false ); break;
			case ws_wheel: wv2::MouseInput( wv2::M_WHEEL, s_mouse_x, s_mouse_y, c.m_a * WHEEL_DELTA / 100 ); break;
			case ws_keychar: wv2::KeyInput( wv2::K_CHAR, static_cast< std::uint32_t >( c.m_a ), key_mods( ) ); break;
			case ws_keydown: wv2::KeyInput( wv2::K_DOWN, static_cast< std::uint32_t >( c.m_a ), key_mods( ) ); break;
			case ws_keyup: wv2::KeyInput( wv2::K_UP, static_cast< std::uint32_t >( c.m_a ), key_mods( ) ); break;
			case ws_clearcache:
				set_status( "clearing browsing data..." );
				wv2::ClearData( );
				break;
			case ws_clearmem:
				s_resume_url = s_cur_url;
				n_extras::log( "web: clear memory -- restarting the browser at %.160s", s_resume_url.c_str( ) );
				wv2_drop( true );
				set_status( "restarting browser..." );
				return;
			default: break;
			}
		}
	}

	/* ---- tracing ( game thread ) ---- */
	bool trace( const WsVec3& from, const WsVec3& to, float& fraction, WsVec3& end, WsVec3& normal )
	{
		C_CSPlayerPawn* const pawn = C_CSPlayerPawn::GetLocalPlayer( );
		CRay ray{ };
		CTraceFilter filter{ pawn, CONTENTS_SOLID | CONTENTS_WINDOW, 3, 15 };
		CGameTrace out{ };
		fraction = 1.f;
		__try {
			if ( !TraceManager::TraceShape( Vector3D( from.x, from.y, from.z ), Vector3D( to.x, to.y, to.z ), &ray, &filter, &out ) )
				return false;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
		fraction = out.Fraction;
		end      = WsVec3( out.Position.x, out.Position.y, out.Position.z );
		normal   = WsVec3( out.Normal.x, out.Normal.y, out.Normal.z );
		return true;
	}

	void do_place( )
	{
		if ( !s_view_valid )
			return;
		float fraction;
		WsVec3 end, normal;
		if ( !trace( s_view_origin, s_view_origin + s_view_fwd * 8192.f, fraction, end, normal ) || fraction >= 1.f || WsLen( normal ) < 0.5f ) {
			n_extras::log( "web: place trace missed ( fraction %.3f )", fraction );
			return;
		}

		s_own.m_normal = WsNorm( normal );
		s_own.m_pos    = end + s_own.m_normal * 0.5f;
		WsBasisFromNormal( s_own.m_normal, s_view_fwd, s_own.m_right, s_own.m_up );
		s_own.m_placed = true;
		s_own.reset_vis( );
		++s_share_seq;
		if ( !s_cur_url.empty( ) )
			s_share_url = s_cur_url;
		if ( GET_VARIABLE( g_variables.m_web_auto_play, bool ) && s_alive ) {
			if ( GET_VARIABLE( g_variables.m_web_play_from_start, bool ) )
				exec_js( "window.__fpsPlayFrom0=1" );
			exec_js( k_wsPlayJs );
		}
		n_extras::log( "web: placed at %.1f %.1f %.1f n=%.2f %.2f %.2f eyeDist=%.1f", s_own.m_pos.x, s_own.m_pos.y, s_own.m_pos.z, s_own.m_normal.x,
		               s_own.m_normal.y, s_own.m_normal.z, WsLen( s_view_origin - s_own.m_pos ) );
	}

	/* decal mode: 4x4 cells traced round robin, 4 a frame. ponytail: coarse occlusion, a real depth test needs the game depth buffer */
	void update_vis( geo_t& g, const float ww, const float wh )
	{
		if ( cfg_depth( ) != 0 || !s_view_valid ) {
			std::fill( std::begin( g.m_vis ), std::end( g.m_vis ), true );
			return;
		}
		const float side = WsDot( s_view_origin - g.m_pos, g.m_normal ) > 0.f ? 1.f : -1.f;
		for ( int n = 0; n < 4; ++n ) {
			const int i      = g.m_vis_next;
			g.m_vis_next     = ( g.m_vis_next + 1 ) & 15;
			const float u    = ( static_cast< float >( i & 3 ) + 0.5f ) / 4.f;
			const float v    = ( static_cast< float >( i >> 2 ) + 0.5f ) / 4.f;
			const WsVec3 at  = WsQuadPoint( u, v, g.m_pos, g.m_right, g.m_up, ww, wh ) + g.m_normal * ( 1.f * side );
			float fraction;
			WsVec3 end, normal;
			g.m_vis[ i ] = !trace( s_view_origin, at, fraction, end, normal ) || fraction >= 0.999f;
		}
	}

	/* ---- world quad: clip space mesh built on the game thread, projected on the render thread ---- */
	struct clip_vtx_t {
		float x, y, w, u, v;
	};
	struct draw_t {
		int m_slot  = 0;
		ImU32 m_col = 0;
		std::vector< clip_vtx_t > m_tris{ };
	};
	std::mutex s_draw_lock;
	std::vector< draw_t > s_draws;

	float ( *s_view_matrix )[ 4 ][ 4 ] = nullptr;

	constexpr float k_near_w = 0.1f;

	void push_clipped( const clip_vtx_t ( &tri )[ 3 ], std::vector< clip_vtx_t >& out )
	{
		clip_vtx_t poly[ 4 ];
		int n = 0;
		for ( int i = 0; i < 3; ++i ) {
			const clip_vtx_t& a = tri[ i ];
			const clip_vtx_t& b = tri[ ( i + 1 ) % 3 ];
			const bool ina = a.w >= k_near_w, inb = b.w >= k_near_w;
			if ( ina )
				poly[ n++ ] = a;
			if ( ina != inb && n < 4 ) {
				const float t = ( k_near_w - a.w ) / ( b.w - a.w );
				poly[ n++ ]   = { a.x + ( b.x - a.x ) * t, a.y + ( b.y - a.y ) * t, k_near_w, a.u + ( b.u - a.u ) * t, a.v + ( b.v - a.v ) * t };
			}
		}
		for ( int i = 1; i + 1 < n; ++i ) {
			out.push_back( poly[ 0 ] );
			out.push_back( poly[ i ] );
			out.push_back( poly[ i + 1 ] );
		}
	}

	void build_mesh( const geo_t& g, const float ww, const float wh, const float ( &m )[ 4 ][ 4 ], const bool mirror_u, std::vector< clip_vtx_t >& out )
	{
		const float rad = std::clamp( cfg_round( ), 0.f, std::min( ww, wh ) * 0.5f );

		std::vector< float > vs;
		constexpr int k_rows = 16, k_cols = 16, k_band = 8;
		for ( int i = 0; i <= k_rows; ++i )
			vs.push_back( static_cast< float >( i ) / k_rows );
		if ( rad > 0.01f )
			for ( int k = 1; k < k_band; ++k ) {
				const float d = rad * ( 1.f - std::cos( static_cast< float >( k ) / k_band * 1.57079633f ) ) / wh;
				vs.push_back( d );
				vs.push_back( 1.f - d );
			}
		std::sort( vs.begin( ), vs.end( ) );
		vs.erase( std::unique( vs.begin( ), vs.end( ), []( float a, float b ) { return std::fabs( a - b ) < 1e-4f; } ), vs.end( ) );

		const int rows = static_cast< int >( vs.size( ) );
		std::vector< clip_vtx_t > grid( static_cast< std::size_t >( rows ) * ( k_cols + 1 ) );
		for ( int r = 0; r < rows; ++r ) {
			const float v  = vs[ r ];
			const float dy = std::min( v, 1.f - v ) * wh;
			float inset    = 0.f;
			if ( dy < rad ) {
				const float k = rad - dy;
				inset         = rad - std::sqrt( std::max( 0.f, rad * rad - k * k ) );
			}
			const float u0 = inset / ww;
			for ( int c = 0; c <= k_cols; ++c ) {
				const float u  = u0 + ( 1.f - 2.f * u0 ) * static_cast< float >( c ) / k_cols;
				const WsVec3 p = WsQuadPoint( u, v, g.m_pos, g.m_right, g.m_up, ww, wh );
				clip_vtx_t& o  = grid[ static_cast< std::size_t >( r ) * ( k_cols + 1 ) + c ];
				o.x            = m[ 0 ][ 0 ] * p.x + m[ 0 ][ 1 ] * p.y + m[ 0 ][ 2 ] * p.z + m[ 0 ][ 3 ];
				o.y            = m[ 1 ][ 0 ] * p.x + m[ 1 ][ 1 ] * p.y + m[ 1 ][ 2 ] * p.z + m[ 1 ][ 3 ];
				o.w            = m[ 3 ][ 0 ] * p.x + m[ 3 ][ 1 ] * p.y + m[ 3 ][ 2 ] * p.z + m[ 3 ][ 3 ];
				o.u            = mirror_u ? 1.f - u : u;
				o.v            = v;
			}
		}

		for ( int r = 0; r + 1 < rows; ++r )
			for ( int c = 0; c < k_cols; ++c ) {
				const clip_vtx_t& a = grid[ static_cast< std::size_t >( r ) * ( k_cols + 1 ) + c ];
				const clip_vtx_t& b = grid[ static_cast< std::size_t >( r ) * ( k_cols + 1 ) + c + 1 ];
				const clip_vtx_t& d = grid[ static_cast< std::size_t >( r + 1 ) * ( k_cols + 1 ) + c ];
				const clip_vtx_t& e = grid[ static_cast< std::size_t >( r + 1 ) * ( k_cols + 1 ) + c + 1 ];

				const float cu = ( static_cast< float >( c ) + 0.5f ) / k_cols, cv = ( vs[ r ] + vs[ r + 1 ] ) * 0.5f;
				if ( !g.m_vis[ std::clamp( static_cast< int >( cv * 4.f ), 0, 3 ) * 4 + std::clamp( static_cast< int >( cu * 4.f ), 0, 3 ) ] )
					continue;
				if ( a.w < k_near_w && b.w < k_near_w && d.w < k_near_w && e.w < k_near_w )
					continue;

				const clip_vtx_t t0[ 3 ] = { a, b, e };
				const clip_vtx_t t1[ 3 ] = { a, e, d };
				push_clipped( t0, out );
				push_clipped( t1, out );
			}
	}

	ImU32 world_color( )
	{
		const float a = std::clamp( GET_VARIABLE( g_variables.m_web_world_opacity, float ), 0.f, 1.f );
		return IM_COL32( 255, 255, 255, static_cast< int >( a * 255.f + 0.5f ) );
	}

	bool add_draw( const geo_t& g, const int slot, const float ww, const float wh, const float ( &m )[ 4 ][ 4 ], std::vector< draw_t >& out )
	{
		if ( !g.m_placed )
			return false;
		const bool facing = WsDot( s_view_origin - g.m_pos, g.m_normal ) > 0.f;
		if ( !facing && cfg_back( ) == 1 )
			return false;
		draw_t d{ };
		d.m_slot = slot;
		d.m_col  = world_color( );
		build_mesh( g, ww, wh, m, !facing && cfg_back( ) == 2, d.m_tris );
		if ( d.m_tris.empty( ) )
			return false;
		out.push_back( std::move( d ) );
		return true;
	}

	/* ---- botox network peer screens ---- */
	struct peer_t {
		int m_sender = 0;
		bool m_started = false, m_ready = false;
		int m_restarts = 0;
		geo_t m_geo{ };
		float m_scale = 1.f;
		int m_aspect = 0, m_res_w = 0, m_res_h = 0;
		std::string m_url{ }, m_shown_url{ };
		float m_atten = 1.f, m_last_vol = -1.f;
		std::uint64_t m_vol_ms = 0;
		float m_media_time = 0.f;
		bool m_media_paused = false, m_media_pending = false;
	};
	peer_t s_peers[ wv2::k_peers ];

	int peer_find( const int sender )
	{
		for ( int i = 0; i < wv2::k_peers; ++i )
			if ( s_peers[ i ].m_sender == sender )
				return i;
		return -1;
	}

	void peer_free( const int i )
	{
		peer_t& p = s_peers[ i ];
		wv2::PeerStop( i + 1 );
		free_slot_pixels( i + 1 );
		p = peer_t{ };
	}

	void peers_hide_all( )
	{
		for ( int i = 0; i < wv2::k_peers; ++i )
			if ( s_peers[ i ].m_sender ) {
				n_extras::log( "web: peer %d screen dropped", s_peers[ i ].m_sender );
				peer_free( i );
			}
	}

	void peers_tick( )
	{
		const std::uint64_t now = ms( );
		for ( int i = 0; i < wv2::k_peers; ++i ) {
			peer_t& p = s_peers[ i ];
			if ( !p.m_sender )
				continue;
			const int slot = i + 1;
			int rw, rh;
			WsAspectRes( p.m_aspect, cfg_res( ), rw, rh );

			if ( !p.m_started ) {
				if ( p.m_restarts > 3 )
					continue;
				if ( !wv2::PeerStart( slot, rw, rh, &peer_sink, &nav_filter ) ) {
					p.m_restarts = 4;
					n_extras::log( "web: peer %d browser did not start", p.m_sender );
					continue;
				}
				p.m_started = true;
				p.m_ready   = false;
				p.m_res_w   = rw;
				p.m_res_h   = rh;
				p.m_shown_url.clear( );
				n_extras::log( "web: peer %d browser starting (slot %d)", p.m_sender, slot );
			} else if ( rw != p.m_res_w || rh != p.m_res_h ) {
				p.m_res_w = rw;
				p.m_res_h = rh;
				wv2::PeerResize( slot, rw, rh );
			}

			bool drop = false;
			wv2::Event e;
			while ( !drop && wv2::PeerPollEvent( slot, e ) ) {
				switch ( e.type ) {
				case wv2::EV_READY:
					p.m_ready = true;
					wv2::PeerAddStartScript( slot, k_guard_js );
					wv2::PeerAddStartScript( slot, k_wsEndedJs );
					if ( k_adblock )
						wv2::PeerAddStartScript( slot, ad_js( ).c_str( ) );
					if ( k_smooth )
						wv2::PeerAddStartScript( slot, k_wsSmoothJs );
					n_extras::log( "web: peer %d browser ready", p.m_sender );
					break;
				case wv2::EV_FINISHED:
					p.m_last_vol = -1.f;
					if ( GET_VARIABLE( g_variables.m_web_auto_play, bool ) )
						wv2::PeerExecJs( slot, k_wsPlayJs );
					break;
				case wv2::EV_FAILED:
				case wv2::EV_CRASHED:
					n_extras::log( "web: peer %d browser %s -- %s", p.m_sender, e.a.c_str( ), p.m_restarts < 3 ? "restarting" : "giving up" );
					drop = true;
					break;
				default: break;
				}
			}
			if ( drop ) {
				wv2::PeerStop( slot );
				p.m_started = p.m_ready = false;
				++p.m_restarts;
				continue;
			}
			if ( !p.m_ready )
				continue;

			if ( !p.m_url.empty( ) && p.m_url != p.m_shown_url ) {
				p.m_shown_url = p.m_url;
				wv2::PeerNavigate( slot, p.m_url.c_str( ) );
			}

			float vol = cfg_volume( );
			if ( cfg_vol_distance( ) )
				vol *= p.m_atten;
			if ( std::fabs( vol - p.m_last_vol ) > 0.02f || now - p.m_vol_ms > 1000 ) {
				char js[ 256 ];
				volume_js( js, sizeof( js ), vol );
				wv2::PeerExecJs( slot, js );
				p.m_last_vol = vol;
				p.m_vol_ms   = now;
			}

			if ( p.m_media_pending ) {
				p.m_media_pending = false;
				char js[ 640 ];
				media_sync_js( js, sizeof( js ), p.m_media_time, p.m_media_paused );
				wv2::PeerExecJs( slot, js );
			}
		}
	}

	float atten_at( const WsVec3& pos )
	{
		if ( !cfg_vol_distance( ) || !s_view_valid )
			return 1.f;
		const float d  = WsLen( s_view_origin - pos );
		const float n0 = GET_VARIABLE( g_variables.m_web_volume_near, float );
		const float f0 = std::max( GET_VARIABLE( g_variables.m_web_volume_far, float ), n0 + 1.f );
		return d <= n0 ? 1.f : ( d >= f0 ? 0.f : 1.f - ( d - n0 ) / ( f0 - n0 ) );
	}

	/* ---- crosshair on the placed screen ---- */
	void crosshair_input( )
	{
		bool in = false;
		float t;
		if ( s_own.m_placed && s_view_valid && !g_menu.m_opened && WsRayPlane( s_view_origin, s_view_fwd, s_own.m_pos, s_own.m_normal, t ) ) {
			float u, v, ww, wh;
			world_dims( ww, wh );
			WsQuadUV( s_view_origin + s_view_fwd * t, s_own.m_pos, s_own.m_right, s_own.m_up, ww, wh, u, v );
			in = WsInQuad( u, v );
			if ( in && cfg_depth( ) == 0 && t > 2.f ) {
				float fraction;
				WsVec3 end, normal;
				if ( trace( s_view_origin, s_view_origin + s_view_fwd * ( t - 2.f ), fraction, end, normal ) && fraction < 1.f )
					in = false;
			}
			if ( in ) {
				const bool facing = WsDot( s_view_origin - s_own.m_pos, s_own.m_normal ) > 0.f;
				s_cross_u         = ( !facing && cfg_back( ) == 2 ) ? 1.f - u : u;
				s_cross_v         = v;
			}
		}
		s_cross_inside = in;

		if ( s_own.m_placed && s_view_valid && GET_VARIABLE( g_variables.m_web_crosshair_pointer, bool ) && !keys_blocked( ) ) {
			const int click_key  = key_of( GET_VARIABLE( g_variables.m_web_click_key, key_bind_t ) );
			const int rclick_key = key_of( GET_VARIABLE( g_variables.m_web_right_click_key, key_bind_t ) );
			const bool click_now = in && click_key > 0 && click_key < 256 && ( GetAsyncKeyState( click_key ) & 0x8000 ) != 0;
			const bool r_now     = in && rclick_key > 0 && rclick_key < 256 && ( GetAsyncKeyState( rclick_key ) & 0x8000 ) != 0;
			if ( in && ( !cfg_click_only( ) || click_now || r_now || s_mouse_down_world || s_r_down_world ) ) {
				mouse_at( s_cross_u, s_cross_v );
				s_ptr_on_page = true;
			} else if ( s_ptr_on_page && !in ) {
				mouse_park( );
				s_ptr_on_page = false;
			}
			if ( click_now != s_mouse_down_world ) {
				mouse_button( click_now );
				s_mouse_down_world = click_now;
			}
			if ( r_now != s_r_down_world ) {
				mouse_right( r_now );
				s_r_down_world = r_now;
			}
			if ( cfg_click_only( ) && s_ptr_on_page && !click_now && !r_now ) {
				mouse_park( );
				s_ptr_on_page = false;
			}
		} else {
			if ( s_mouse_down_world ) {
				mouse_button( false );
				s_mouse_down_world = false;
			}
			if ( s_r_down_world ) {
				mouse_right( false );
				s_r_down_world = false;
			}
			if ( s_ptr_on_page ) {
				mouse_park( );
				s_ptr_on_page = false;
			}
		}
	}

	/* ---- panel ( render thread, inside the imgui frame ) ---- */
	constexpr float k_web_round = 5.f;
	ImVec2 s_img_pos( 0.f, 0.f ), s_img_size( 0.f, 0.f );
	bool s_mouse_down_panel = false;

	constexpr int k_nav_keys[] = { VK_BACK, VK_RETURN, VK_TAB, VK_DELETE, VK_ESCAPE, VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_HOME, VK_END, VK_PRIOR, VK_NEXT };
	bool s_nav_down[ std::size( k_nav_keys ) ]{ };

	void panel_keys_release( )
	{
		for ( std::size_t i = 0; i < std::size( k_nav_keys ); ++i )
			if ( s_nav_down[ i ] ) {
				s_nav_down[ i ] = false;
				post( ws_keyup, k_nav_keys[ i ] );
			}
	}

	void panel_keys( )
	{
		ImGuiIO& io = ImGui::GetIO( );
		if ( io.WantTextInput || !n_extras::game_focused( ) ) {
			panel_keys_release( );
			return;
		}
		for ( int i = 0; i < io.InputQueueCharacters.Size; ++i )
			if ( io.InputQueueCharacters[ i ] >= 32 )
				post( ws_keychar, static_cast< int >( io.InputQueueCharacters[ i ] ) );
		for ( std::size_t i = 0; i < std::size( k_nav_keys ); ++i ) {
			const bool down = ( GetAsyncKeyState( k_nav_keys[ i ] ) & 0x8000 ) != 0;
			if ( down == s_nav_down[ i ] )
				continue;
			s_nav_down[ i ] = down;
			post( down ? ws_keydown : ws_keyup, k_nav_keys[ i ] );
		}
	}

	bool web_button( const char* id, const char* label, const ImVec2 size, const int icon = 0 )
	{
		const ImVec2 p     = ImGui::GetCursorScreenPos( );
		const bool pressed = ImGui::InvisibleButton( id, size );
		const bool hov = ImGui::IsItemHovered( ), held = ImGui::IsItemActive( );

		ImGuiStorage* st  = ImGui::GetStateStorage( );
		const ImGuiID sid = ImGui::GetItemID( );
		float ht          = st->GetFloat( sid, 0.f );
		ht += ( ( hov ? 1.f : 0.f ) - ht ) * std::min( 1.f, ImGui::GetIO( ).DeltaTime * 10.f );
		st->SetFloat( sid, ht );

		ImDrawList* dl = ImGui::GetWindowDrawList( );
		const ImVec2 q( p.x + size.x, p.y + size.y );
		if ( icon != 4 ) {
			dl->AddRectFilled( p, q, IM_COL32( 255, 255, 255, held ? 20 : static_cast< int >( 10 + ht * 8 ) ), 5.f );
			dl->AddRect( p, q, IM_COL32( 255, 255, 255, static_cast< int >( 18 + ht * 14 ) ), 5.f, 0, 1.f );
		}

		const int lv   = held ? 210 : static_cast< int >( 164 + ht * 30 );
		const ImU32 tc = IM_COL32( lv, lv, lv + 4, 255 );
		const ImVec2 c( ( p.x + q.x ) * 0.5f, ( p.y + q.y ) * 0.5f );
		const float s = size.y * 0.2f;
		switch ( icon ) {
		case 1:
		case 2: {
			const float d         = icon == 1 ? s * 0.55f : -s * 0.55f;
			const ImVec2 pts[ 3 ] = { ImVec2( c.x + d, c.y - s ), ImVec2( c.x - d, c.y ), ImVec2( c.x + d, c.y + s ) };
			dl->AddPolyline( pts, 3, tc, 0, 1.6f );
			break;
		}
		case 3: {
			const float pi = 3.14159265f, a1 = pi * 1.8f;
			dl->PathArcTo( c, s, pi * 0.3f, a1, 16 );
			dl->PathStroke( tc, 0, 1.6f );
			const ImVec2 e( c.x + std::cos( a1 ) * s, c.y + std::sin( a1 ) * s );
			const ImVec2 t( -std::sin( a1 ), std::cos( a1 ) ), n( std::cos( a1 ), std::sin( a1 ) );
			dl->AddTriangleFilled( ImVec2( e.x + t.x * s * 0.6f, e.y + t.y * s * 0.6f ), ImVec2( e.x + n.x * s * 0.45f, e.y + n.y * s * 0.45f ),
			                       ImVec2( e.x - n.x * s * 0.45f, e.y - n.y * s * 0.45f ), tc );
			break;
		}
		case 4:
			dl->AddLine( ImVec2( c.x - s, c.y - s ), ImVec2( c.x + s, c.y + s ), tc, 1.6f );
			dl->AddLine( ImVec2( c.x - s, c.y + s ), ImVec2( c.x + s, c.y - s ), tc, 1.6f );
			break;
		default: {
			const ImVec2 ts = ImGui::CalcTextSize( label );
			dl->AddText( ImVec2( c.x - ts.x * 0.5f, c.y - ts.y * 0.5f ), tc, label );
		}
		}
		return pressed;
	}

	void panel_chromeless( ID3D11ShaderResourceView* srv )
	{
		if ( !srv || s_img_size.x < 2.f || s_img_size.y < 2.f )
			return;
		ImGui::SetNextWindowPos( s_img_pos );
		ImGui::SetNextWindowSize( s_img_size );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0, 0 ) );
		constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground |
		                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
		if ( ImGui::Begin( "##websurf_bare", nullptr, flags ) ) {
			const float pa = std::clamp( GET_VARIABLE( g_variables.m_web_panel_opacity, float ), 0.f, 1.f );
			ImGui::GetWindowDrawList( )->AddImageRounded( srv, s_img_pos, ImVec2( s_img_pos.x + s_img_size.x, s_img_pos.y + s_img_size.y ), ImVec2( 0, 0 ),
			                                              ImVec2( 1, 1 ), IM_COL32( 255, 255, 255, static_cast< int >( pa * 255.f + 0.5f ) ), k_web_round );
		}
		ImGui::End( );
		ImGui::PopStyleVar( );
	}

	void panel( )
	{
		ID3D11ShaderResourceView* const srv = s_tex[ 0 ].m_srv;
		if ( cfg_panel_always( ) && g_menu.m_anim_progress < 1.f )
			panel_chromeless( srv );
		if ( !menu_visible( ) )
			return;
		const bool live = g_menu.m_opened;

		const float pa     = std::clamp( GET_VARIABLE( g_variables.m_web_panel_opacity, float ), 0.f, 1.f );
		const float aspect = s_tex[ 0 ].m_tex_h > 0 ? static_cast< float >( s_tex[ 0 ].m_tex_w ) / static_cast< float >( s_tex[ 0 ].m_tex_h ) : 16.f / 9.f;
		const float w      = 480.f;

		static int s_last_aspect = -1;
		const bool reshape       = s_last_aspect != -1 && s_last_aspect != cfg_aspect( );
		s_last_aspect            = cfg_aspect( );
		if ( reshape ) {
			const WsAspect& as = WsAspectAt( cfg_aspect( ) );
			const float ar     = static_cast< float >( as.w ) / static_cast< float >( as.h );
			ImGui::SetNextWindowSize( ar < 1.f ? ImVec2( w * 0.75f * ar, w * 0.75f + 110.f ) : ImVec2( w, w / ar + 110.f ), ImGuiCond_Always );
		} else
			ImGui::SetNextWindowSize( ImVec2( w, w / aspect + 110.f ), ImGuiCond_FirstUseEver );

		ImGui::PushStyleVar( ImGuiStyleVar_WindowRounding, k_web_round );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.f );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 10.f, 10.f ) );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowMinSize, ImVec2( 240.f, 160.f ) );
		ImGui::PushStyleVar( ImGuiStyleVar_FrameRounding, 5.f );
		ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( 10.f, 5.f ) );
		ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, 1.f );
		ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, ImVec2( 6.f, 6.f ) );
		ImGui::PushStyleColor( ImGuiCol_ResizeGrip, IM_COL32( 0, 0, 0, 0 ) );
		ImGui::PushStyleColor( ImGuiCol_ResizeGripHovered, IM_COL32( 255, 255, 255, 20 ) );
		ImGui::PushStyleColor( ImGuiCol_ResizeGripActive, IM_COL32( 255, 255, 255, 40 ) );
		ImGui::PushStyleColor( ImGuiCol_FrameBg, IM_COL32( 255, 255, 255, 10 ) );
		ImGui::PushStyleColor( ImGuiCol_FrameBgHovered, IM_COL32( 255, 255, 255, 18 ) );
		ImGui::PushStyleColor( ImGuiCol_FrameBgActive, IM_COL32( 255, 255, 255, 20 ) );
		ImGui::PushStyleColor( ImGuiCol_Border, IM_COL32( 255, 255, 255, 18 ) );
		ImGui::PushStyleColor( ImGuiCol_Text, IM_COL32( 210, 210, 214, 255 ) );
		ImGui::PushFont( ImGui::GetIO( ).FontDefault );
		const auto pop_all = [ ] {
			ImGui::End( );
			ImGui::PopFont( );
			ImGui::PopStyleColor( 8 );
			ImGui::PopStyleVar( 8 );
		};

		if ( !ImGui::Begin( "Web##websurf", nullptr,
		                    ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
		                        ImGuiWindowFlags_NoScrollWithMouse | ( live ? 0 : ImGuiWindowFlags_NoInputs ) ) ) {
			pop_all( );
			return;
		}

		const float hdr_h = 25.f;
		{
			const ImVec2 wp = ImGui::GetWindowPos( ), ws = ImGui::GetWindowSize( );
			const ImVec2 we( wp.x + ws.x, wp.y + ws.y );
			ImDrawList* dl = ImGui::GetWindowDrawList( );
			ImGui::PushClipRect( wp, we, false );
			const ImVec4 bg = ImGui::GetStyle( ).Colors[ ImGuiCol_WindowBg ];
			dl->AddRectFilled( wp, we, ImColor( bg.x, bg.y, bg.z, bg.w * pa ), k_web_round );
			dl->AddRectFilled( wp, ImVec2( we.x, wp.y + hdr_h ), ImColor( 25 / 255.f, 25 / 255.f, 25 / 255.f, pa ), k_web_round, ImDrawFlags_RoundCornersTop );
			dl->AddRect( wp, we, IM_COL32( 50, 50, 50, 255 ), k_web_round );
			RenderFadedGradientLine( dl, ImVec2( wp.x, wp.y + hdr_h - 1.f ), ImVec2( ws.x, 1.f ), ImGui::GetColorU32( ImGuiCol_Accent ) );
			ImGui::PopClipRect( );

			if ( ImFont* tf = g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ] ) {
				const ImVec2 ts = tf->CalcTextSizeA( tf->FontSize, FLT_MAX, 0.f, "web" );
				dl->AddText( tf, tf->FontSize, ImVec2( wp.x + ( ws.x - ts.x ) * 0.5f, wp.y + ( hdr_h - ts.y ) * 0.5f ), IM_COL32( 255, 255, 255, 255 ), "web" );
			}

			ImGui::SetCursorScreenPos( ImVec2( we.x - 24.f, wp.y + ( hdr_h - 18.f ) * 0.5f ) );
			if ( web_button( "##webclose", nullptr, ImVec2( 18.f, 18.f ), 4 ) )
				GET_VARIABLE( g_variables.m_web_panel, bool ) = false;
			ImGui::SetCursorPos( ImVec2( ImGui::GetStyle( ).WindowPadding.x, hdr_h + 10.f ) );
		}

		static char s_url[ 512 ] = { };
		static bool s_url_init   = false;
		if ( !s_url_init ) {
			strncpy_s( s_url, GET_VARIABLE( g_variables.m_web_url, std::string ).c_str( ), _TRUNCATE );
			s_url_init = true;
		}

		const float fh  = 17.f;
		const float gap = ImGui::GetStyle( ).ItemSpacing.x;
		if ( web_button( "##webback", nullptr, ImVec2( fh, fh ), 1 ) )
			post( ws_back );
		ImGui::SameLine( );
		if ( web_button( "##webfwd", nullptr, ImVec2( fh, fh ), 2 ) )
			post( ws_fwd );
		ImGui::SameLine( );
		if ( web_button( "##webreload", nullptr, ImVec2( fh, fh ), 3 ) )
			post( ws_reload );
		ImGui::SameLine( );
		bool entered = false;
		if ( ImGui::BeginChild( "##weburlrow", ImVec2( ImGui::GetContentRegionAvail( ).x - 44.f - gap, fh ), false,
		                        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse ) ) {
			ImGui::SetCursorPosY( ImGui::GetCursorPosY( ) - 10.f );
			ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( 0.f, 0.f ) );
			ImGui::SetNextItemWidth( -FLT_MIN );
			entered = ImGui::InputTextWithHint( "##weburl", "https://...", s_url, sizeof( s_url ), ImGuiInputTextFlags_EnterReturnsTrue );
			ImGui::PopStyleVar( );
		}
		ImGui::EndChild( );
		ImGui::SameLine( );
		if ( web_button( "##webgo", "Go", ImVec2( 44.f, fh ) ) || entered ) {
			GET_VARIABLE( g_variables.m_web_url, std::string ) = s_url;
			post( ws_nav, 0, 0, s_url );
		}

		const float btn_w = ( ImGui::GetContentRegionAvail( ).x - gap * 3.f ) / 4.f;
		const bool narrow = btn_w < ImGui::CalcTextSize( "Clear memory" ).x + 12.f;
		if ( web_button( "##webplace", "Place", ImVec2( btn_w, fh ) ) )
			Web_PlaceAtCrosshair( );
		ImGui::SameLine( );
		if ( web_button( "##webremove", "Remove", ImVec2( btn_w, fh ) ) )
			Web_Unplace( );
		ImGui::SameLine( );
		if ( web_button( "##webclear", narrow ? "Cache" : "Clear cache", ImVec2( btn_w, fh ) ) )
			Web_ClearCache( );
		ImGui::SameLine( );
		if ( web_button( "##webclrmem", narrow ? "Memory" : "Clear memory", ImVec2( btn_w, fh ) ) )
			Web_ClearMemory( );

		const ImVec2 avail = ImGui::GetContentRegionAvail( );
		float dw = avail.x, dh = dw / aspect;
		if ( dh > avail.y && avail.y > 1.f ) {
			dh = avail.y;
			dw = dh * aspect;
		}

		const ImVec2 p0 = ImGui::GetCursorScreenPos( );
		if ( !srv ) {
			ImGui::TextDisabled( "%s", Web_Status( ) );
			pop_all( );
			return;
		}

		ImGui::Dummy( ImVec2( dw, dh ) );
		ImGui::GetWindowDrawList( )->AddImageRounded( srv, p0, ImVec2( p0.x + dw, p0.y + dh ), ImVec2( 0, 0 ), ImVec2( 1, 1 ),
		                                              IM_COL32( 255, 255, 255, static_cast< int >( pa * 255.f + 0.5f ) ), k_web_round );
		s_img_pos  = p0;
		s_img_size = ImVec2( dw, dh );

		const bool down  = ImGui::IsMouseDown( ImGuiMouseButton_Left );
		const bool rdown = ImGui::IsMouseDown( ImGuiMouseButton_Right );
		static bool s_r_down_panel = false, s_panel_ptr_in = false;
		if ( ImGui::IsItemHovered( ) && dw > 1.f && dh > 1.f ) {
			const ImVec2 m = ImGui::GetIO( ).MousePos;
			const float u = ( m.x - p0.x ) / dw, v = ( m.y - p0.y ) / dh;
			int rw, rh;
			res( rw, rh );
			const int px = static_cast< int >( u * static_cast< float >( rw ) ), py = static_cast< int >( v * static_cast< float >( rh ) );
			const float wheel = ImGui::GetIO( ).MouseWheel;
			if ( !cfg_click_only( ) || down || rdown || s_mouse_down_panel || s_r_down_panel || wheel != 0.f ) {
				post( ws_mmove, px, py );
				s_panel_ptr_in = true;
			}
			if ( down != s_mouse_down_panel ) {
				post( down ? ws_mdown : ws_mup );
				s_mouse_down_panel = down;
			}
			if ( rdown != s_r_down_panel ) {
				post( rdown ? ws_rdown : ws_rup );
				s_r_down_panel = rdown;
			}
			if ( wheel != 0.f )
				post( ws_wheel, static_cast< int >( wheel * 100.f ) );
			if ( cfg_click_only( ) && !down && !rdown &&
			     ( wheel != 0.f || ImGui::IsMouseReleased( ImGuiMouseButton_Left ) || ImGui::IsMouseReleased( ImGuiMouseButton_Right ) ) ) {
				post( ws_mmove, k_away, k_away );
				s_panel_ptr_in = false;
			}
		} else {
			if ( s_mouse_down_panel && !down ) {
				post( ws_mup );
				s_mouse_down_panel = false;
			}
			if ( s_r_down_panel && !rdown ) {
				post( ws_rup );
				s_r_down_panel = false;
			}
			if ( s_panel_ptr_in && !s_mouse_down_panel && !s_r_down_panel ) {
				post( ws_mmove, k_away, k_away );
				s_panel_ptr_in = false;
			}
		}
		if ( live && ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) )
			panel_keys( );
		else
			panel_keys_release( );

		pop_all( );
	}

	void draw_world( ImDrawList* list )
	{
		std::vector< draw_t > draws;
		{
			std::scoped_lock lock( s_draw_lock );
			draws = s_draws;
		}
		if ( draws.empty( ) )
			return;

		/* background list is never dpi scaled: screen px, not the logical DisplaySize */
		const ImVec2 size( g_ctx.m_width, g_ctx.m_height );
		const float hw = size.x * 0.5f, hh = size.y * 0.5f;
		static bool s_logged = false;
		for ( const draw_t& d : draws ) {
			ID3D11ShaderResourceView* const srv = s_tex[ d.m_slot ].m_srv;
			if ( !srv || d.m_tris.size( ) < 3 )
				continue;
			if ( !s_logged ) {
				s_logged = true;
				n_extras::log( "web: first world draw slot %d tris %zu display %.0fx%.0f", d.m_slot, d.m_tris.size( ) / 3, size.x, size.y );
			}
			list->PushTextureID( srv );
			for ( std::size_t i = 0; i + 2 < d.m_tris.size( ); i += 3 ) {
				list->PrimReserve( 3, 3 );
				const ImDrawIdx base = static_cast< ImDrawIdx >( list->_VtxCurrentIdx );
				for ( int k = 0; k < 3; ++k ) {
					const clip_vtx_t& v = d.m_tris[ i + k ];
					list->PrimWriteVtx( ImVec2( hw * ( 1.f + v.x / v.w ), hh * ( 1.f - v.y / v.w ) ), ImVec2( v.u, v.v ), d.m_col );
				}
				list->PrimWriteIdx( base );
				list->PrimWriteIdx( static_cast< ImDrawIdx >( base + 1 ) );
				list->PrimWriteIdx( static_cast< ImDrawIdx >( base + 2 ) );
			}
			list->PopTextureID( );
		}
	}
}

/* ---- menu_deps ---- */
void Web_PlaceAtCrosshair( ) { s_place_requested = true; }
void Web_Navigate( const char* url )
{
	if ( url && *url )
		post( ws_nav, 0, 0, url );
}
void Web_Unplace( ) { post( ws_unplace ); }
void Web_ClearCache( ) { post( ws_clearcache ); }
void Web_ClearMemory( ) { post( ws_clearmem ); }

const char* Web_Status( )
{
	if ( !cfg_on( ) )
		return "";
	if ( !s_alive )
		return s_status;
	if ( !s_have_tex )
		return s_paints ? "painting, texture not up yet" : "browser up, no paint delivered yet";
	return "drawing";
}

/* ---- botox network share ---- */
bool Web_ShareGet( web_share_t& out )
{
	if ( !cfg_on( ) )
		return false;
	out.m_placed = s_own.m_placed;
	out.m_pos[ 0 ] = s_own.m_pos.x;
	out.m_pos[ 1 ] = s_own.m_pos.y;
	out.m_pos[ 2 ] = s_own.m_pos.z;
	out.m_normal[ 0 ] = s_own.m_normal.x;
	out.m_normal[ 1 ] = s_own.m_normal.y;
	out.m_normal[ 2 ] = s_own.m_normal.z;
	out.m_right[ 0 ] = s_own.m_right.x;
	out.m_right[ 1 ] = s_own.m_right.y;
	out.m_right[ 2 ] = s_own.m_right.z;
	out.m_scale  = cfg_scale( );
	out.m_aspect = cfg_aspect( );
	out.m_seq    = s_share_seq;
	out.m_url    = !s_share_url.empty( ) ? s_share_url : !s_cur_url.empty( ) ? s_cur_url : GET_VARIABLE( g_variables.m_web_url, std::string );
	out.m_media  = s_share_ms && ms( ) - s_share_ms < 3000;
	out.m_time   = s_share_time;
	out.m_paused = s_share_paused;
	return true;
}

bool Web_On( ) { return cfg_on( ) && !g_ctx.m_unloading; }

bool Web_PeerShow( const int sender, const web_share_t& in )
{
	if ( !cfg_on( ) || g_ctx.m_unloading || !in.m_placed || sender <= 0 )
		return false;
	static int s_runtime = -1;
	if ( s_runtime < 0 ) {
		char v[ 64 ];
		s_runtime = wv2::RuntimeVersion( v, sizeof( v ) ) ? 1 : 0;
	}
	if ( !s_runtime )
		return false;

	int i = peer_find( sender );
	if ( i < 0 ) {
		for ( int k = 0; k < wv2::k_peers && i < 0; ++k )
			if ( !s_peers[ k ].m_sender )
				i = k;
		if ( i < 0 ) {
			static std::uint64_t s_full_log = 0;
			if ( ms( ) - s_full_log > 10000 ) {
				s_full_log = ms( );
				n_extras::log( "web: peer %d screen skipped, all %d slots busy", sender, wv2::k_peers );
			}
			return false;
		}
		s_peers[ i ].m_sender = sender;
	}

	peer_t& p         = s_peers[ i ];
	p.m_geo.m_normal  = WsNorm( WsVec3( in.m_normal[ 0 ], in.m_normal[ 1 ], in.m_normal[ 2 ] ) );
	p.m_geo.m_right   = WsNorm( WsVec3( in.m_right[ 0 ], in.m_right[ 1 ], in.m_right[ 2 ] ) );
	p.m_geo.m_up      = WsNorm( WsCross( p.m_geo.m_normal, p.m_geo.m_right ) );
	p.m_geo.m_pos     = WsVec3( in.m_pos[ 0 ], in.m_pos[ 1 ], in.m_pos[ 2 ] );
	p.m_geo.m_placed  = true;
	p.m_geo.reset_vis( );
	p.m_scale         = in.m_scale;
	p.m_aspect        = ( in.m_aspect >= 0 && in.m_aspect < k_wsAspectCount ) ? in.m_aspect : 0;
	const std::string url = WsNormalizeUrl( in.m_url );
	if ( !url.empty( ) )
		p.m_url = url;
	n_extras::log( "web: peer %d screen slot %d at %.1f %.1f %.1f url=%.160s", sender, i + 1, p.m_geo.m_pos.x, p.m_geo.m_pos.y, p.m_geo.m_pos.z,
	               p.m_url.c_str( ) );
	return true;
}

void Web_PeerHide( const int sender )
{
	const int i = peer_find( sender );
	if ( i < 0 )
		return;
	n_extras::log( "web: peer %d screen removed", sender );
	peer_free( i );
}

void Web_PeerMedia( const int sender, const float time, const bool paused )
{
	const int i = peer_find( sender );
	if ( i < 0 || !std::isfinite( time ) || time < 0.f )
		return;
	s_peers[ i ].m_media_time    = time;
	s_peers[ i ].m_media_paused  = paused;
	s_peers[ i ].m_media_pending = true;
}

bool Web_BlockFire( )
{
	return cfg_on( ) && GET_VARIABLE( g_variables.m_web_block_fire, bool ) && GET_VARIABLE( g_variables.m_web_crosshair_pointer, bool ) && s_own.m_placed &&
	       s_cross_inside;
}

bool Web_OnInput( const unsigned msg, const std::uintptr_t wparam )
{
	if ( g_ctx.m_unloading || !cfg_on( ) || !GET_VARIABLE( g_variables.m_web_scroll_input, bool ) || g_menu.m_opened )
		return false;

	float u, v;
	if ( s_cross_inside ) {
		u = s_cross_u;
		v = s_cross_v;
	} else if ( cfg_panel( ) && cfg_panel_always( ) && s_panel_has_tex ) {
		u = 0.5f;
		v = 0.5f;
	} else
		return false;

	const bool arrow = wparam == VK_UP || wparam == VK_DOWN;
	switch ( msg ) {
	case WM_MOUSEWHEEL: {
		int rw, rh;
		res( rw, rh );
		post( ws_mmove, static_cast< int >( u * static_cast< float >( rw ) ), static_cast< int >( v * static_cast< float >( rh ) ) );
		post( ws_wheel, static_cast< int >( GET_WHEEL_DELTA_WPARAM( wparam ) ) * 100 / WHEEL_DELTA );
		if ( cfg_click_only( ) )
			post( ws_mmove, k_away, k_away );
		return true;
	}
	case WM_KEYDOWN:
		if ( arrow ) {
			post( ws_keydown, static_cast< int >( wparam ) );
			return true;
		}
		break;
	case WM_KEYUP:
		if ( arrow ) {
			post( ws_keyup, static_cast< int >( wparam ) );
			return true;
		}
		break;
	default: break;
	}
	return false;
}

/* ---- module ---- */
void n_extras_web::setup( )
{
	if ( std::uint8_t* const hit = Utils::Memory::SignatureScan( "client.dll", "48 8D 0D ? ? ? ? 48 89 44 24 ? 48 89 4C 24 ? 4C 8D 0D" ) )
		s_view_matrix = reinterpret_cast< float( * )[ 4 ][ 4 ] >( Utils::Memory::RelativeAddress( hit, 3, 7 ) );
	n_extras::log( "web: view matrix %p", static_cast< void* >( s_view_matrix ) );
}

void n_extras_web::shutdown( )
{
	if ( s_wv2 )
		wv2::Stop( );
	for ( int i = 0; i < wv2::k_peers; ++i )
		wv2::PeerStop( i + 1 );
	s_wv2 = s_alive = false;
	{
		std::scoped_lock lock( s_draw_lock );
		s_draws.clear( );
	}
	for ( int slot = 0; slot < k_slots; ++slot ) {
		release_texture( s_tex[ slot ] );
		std::vector< std::uint8_t >( ).swap( s_tex[ slot ].m_out );
		std::scoped_lock lock( s_pix_lock );
		std::vector< std::uint8_t >( ).swap( s_pix[ slot ].m_pixels );
		std::vector< std::uint8_t >( ).swap( s_pix[ slot ].m_in );
	}
	s_own.m_placed = false;
}

void n_extras_web::on_frame_stage( int ) { }

void n_extras_web::on_override_view( CViewSetup* setup )
{
	if ( g_ctx.m_unloading || !setup )
		return;
	WsVec3 fwd, right, up;
	WsAngleVectors( WsVec3( setup->Angles.x, setup->Angles.y, setup->Angles.z ), fwd, right, up );
	s_view_origin = WsVec3( setup->Origin.x, setup->Origin.y, setup->Origin.z );
	s_view_fwd    = fwd;
	s_view_valid  = true;
}

void n_extras_web::on_paint( )
{
	if ( g_ctx.m_unloading )
		return;

	if ( !cfg_on( ) ) {
		if ( s_wv2 ) {
			wv2_drop( true );
			set_status( "off" );
		}
		peers_hide_all( );
		s_own.m_placed = false;
		s_cross_inside = false;
		std::scoped_lock lock( s_draw_lock );
		s_draws.clear( );
		return;
	}

	s_pix_wanted = s_own.m_placed || ( cfg_panel( ) && ( cfg_panel_always( ) || menu_visible( ) ) );
	if ( s_wv2 )
		wv2::SetCaptureEnabled( s_pix_wanted );

	peers_tick( );

	if ( !s_wv2_tried )
		wv2_try_start( );
	if ( s_wv2 ) {
		pump( );
		if ( s_wv2 )
			drain_commands( );
	} else {
		std::scoped_lock lock( s_cmd_lock );
		s_cmds.erase( std::remove_if( s_cmds.begin( ), s_cmds.end( ), []( const ws_cmd_t& c ) { return c.m_op != ws_unplace; } ), s_cmds.end( ) );
	}
	if ( !s_wv2 )
		drain_commands( );

	if ( s_alive ) {
		static int s_last_w = 0, s_last_h = 0;
		int rw, rh;
		res( rw, rh );
		if ( s_last_w != rw || s_last_h != rh ) {
			s_last_w = rw;
			s_last_h = rh;
			wv2::Resize( rw, rh );
		}

		static std::uint64_t s_media_ask = 0;
		if ( s_own.m_placed && GET_VARIABLE( g_variables.m_botox_network_web, bool ) && ms( ) - s_media_ask > 1000 ) {
			s_media_ask = ms( );
			wv2::ExecJsResult( k_media_get_js, k_media_tag );
		}
	}

	if ( !keys_blocked( ) ) {
		const int place_key  = key_of( GET_VARIABLE( g_variables.m_web_place_key, key_bind_t ) );
		const int remove_key = key_of( GET_VARIABLE( g_variables.m_web_remove_key, key_bind_t ) );
		const bool place_now  = place_key > 0 && place_key < 256 && ( GetAsyncKeyState( place_key ) & 0x8000 ) != 0;
		if ( place_now && !s_place_down )
			s_place_requested = true;
		s_place_down          = place_now;
		const bool remove_now = remove_key > 0 && remove_key < 256 && ( GetAsyncKeyState( remove_key ) & 0x8000 ) != 0;
		if ( remove_now && !s_remove_down && s_own.m_placed ) {
			++s_share_seq;
			unplace( );
		}
		s_remove_down = remove_now;
	} else {
		s_place_down = s_remove_down = false;
	}
	if ( s_place_requested.exchange( false ) )
		do_place( );

	float ww, wh;
	world_dims( ww, wh );
	s_dist_atten = s_own.m_placed ? atten_at( s_own.m_pos ) : 1.f;
	for ( peer_t& p : s_peers )
		if ( p.m_sender )
			p.m_atten = atten_at( p.m_geo.m_pos );

	if ( s_alive ) {
		static float s_last_vol = -1.f, s_last_atten = -1.f;
		static std::uint64_t s_last_vol_ms = 0;
		const std::uint64_t now = ms( );
		const float atten       = cfg_vol_distance( ) ? s_dist_atten : 1.f;
		const bool moved        = std::fabs( atten - s_last_atten ) > 0.02f && now - s_last_vol_ms > 150;
		if ( s_last_vol != cfg_volume( ) || moved || now - s_last_vol_ms > 1000 ) {
			s_last_vol    = cfg_volume( );
			s_last_atten  = atten;
			s_last_vol_ms = now;
			apply_volume( );
		}
	}

	crosshair_input( );

	std::vector< draw_t > draws;
	const bool in_game = Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( );
	if ( in_game && s_view_valid && s_view_matrix ) {
		float m[ 4 ][ 4 ];
		std::memcpy( m, *s_view_matrix, sizeof( m ) );
		if ( s_own.m_placed ) {
			update_vis( s_own, ww, wh );
			add_draw( s_own, 0, ww, wh, m, draws );
		}
		for ( int i = 0; i < wv2::k_peers; ++i ) {
			peer_t& p = s_peers[ i ];
			if ( !p.m_sender || !p.m_geo.m_placed )
				continue;
			float pw, ph;
			WsAspectDims( p.m_aspect, p.m_scale, pw, ph );
			update_vis( p.m_geo, pw, ph );
			add_draw( p.m_geo, i + 1, pw, ph, m, draws );
		}
	}
	{
		std::scoped_lock lock( s_draw_lock );
		s_draws.swap( draws );
	}

	static std::uint64_t s_last_log = 0;
	if ( ms( ) - s_last_log > 5000 ) {
		s_last_log = ms( );
		n_extras::log( "web: state alive=%d paints=%ld tex=%dx%d placed=%d panel=%d mode=%d", static_cast< int >( s_alive ), s_paints.load( ), s_tex_w.load( ),
		               s_tex_h.load( ), static_cast< int >( s_own.m_placed ), static_cast< int >( cfg_panel( ) ), cfg_depth( ) );
	}
}

void n_extras_web::on_render( ImDrawList* list )
{
	if ( g_ctx.m_unloading || !list )
		return;
	for ( int slot = 0; slot < k_slots; ++slot )
		upload( slot );
	s_have_tex       = s_tex[ 0 ].m_srv != nullptr;
	s_panel_has_tex  = s_have_tex.load( );
	s_tex_w          = s_tex[ 0 ].m_tex_w;
	s_tex_h          = s_tex[ 0 ].m_tex_h;
	if ( !cfg_on( ) )
		return;

	draw_world( list );
	if ( cfg_panel( ) )
		panel( );
}

void n_extras_web::on_create_move( CUserCmd* cmd )
{
	if ( g_ctx.m_unloading || !cmd || !Web_BlockFire( ) )
		return;
	cmd->SetButton( IN_ATTACK, false );
	int stripped = 0;
	if ( CBaseUserCmdPB* const base = cmd->Base( ); base && base->SubtickMoves.pRep )
		for ( int i = 0; i < base->SubtickMoves.nCurrentSize; ++i ) {
			CSubtickMoveStep* const step = base->SubtickMoves.pRep->tElements[ i ];
			if ( step && ( step->Buttons & IN_ATTACK ) && step->Pressed ) {
				step->Pressed = false;
				++stripped;
			}
		}
	static bool s_logged = false;
	if ( !s_logged ) {
		s_logged = true;
		n_extras::log( "web: block fire cleared IN_ATTACK ( %d subtick press steps released )", stripped );
	}
}

void n_extras_web::on_event( void*, const char* ) { }
void n_extras_web::on_level_init( const char* ) { }

void n_extras_web::on_level_shutdown( )
{
	if ( g_ctx.m_unloading )
		return;
	unplace( );
	s_cross_inside = false;
	peers_hide_all( );
	std::scoped_lock lock( s_draw_lock );
	s_draws.clear( );
}
