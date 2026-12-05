#pragma once

class RelativeMouseMode {
public:
	typedef void( __fastcall* fnSetRelativeMouseMode )( void* _this, bool enable );
	static void __fastcall hkSetRelativeMouseMode( void* _this, bool enable );
	static inline fnSetRelativeMouseMode oSetRelativeMouseMode;

	/* menu open = cursor free ( relative off ), closed = whatever the game last asked for. window thread */
	static void OnMenuToggle( bool open );

private:
	static inline void* pLastThis    = nullptr;
	static inline bool bGameRelative = true;
};
