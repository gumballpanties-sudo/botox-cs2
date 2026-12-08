#include "../hooks.h"
#include "../../menu/menu_deps.h"

void __fastcall RelativeMouseMode::hkSetRelativeMouseMode( void* _this, bool enable )
{
	pLastThis     = _this;
	bGameRelative = enable;

	if ( UI::Toggled )
		return oSetRelativeMouseMode( _this, false );

	return oSetRelativeMouseMode( _this, enable );
}

void RelativeMouseMode::OnMenuToggle( const bool open )
{
	void* const input_system = pLastThis ? pLastThis : static_cast< void* >( Interfaces::pInputSystem );
	if ( !oSetRelativeMouseMode || !input_system )
		return;

	oSetRelativeMouseMode( input_system, open ? false : bGameRelative );

	if ( open && Utils::SDL3::warpMouseInWindow )
		Utils::SDL3::warpMouseInWindow( nullptr, g_ctx.m_width * 0.5f / g_render.m_client_scale.x, g_ctx.m_height * 0.5f / g_render.m_client_scale.y );
}
