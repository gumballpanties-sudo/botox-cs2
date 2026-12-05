#include "world_internal.h"

#include <algorithm>
#include <cstring>
#include <iterator>

/* engine dof. engine2 render view ( 0x18023fbf0 ): CViewSetup +0x4d8 or r_dof_override -> dof constants uploaded, override cvars
   replace setup +0x4dc..+0x4ec. client ( 0x1811e1b53 ) adds DOF2 CoC / Final when those distances are non zero and
   r_depth_of_field > 0. cheat flagged: value written straight, like sun.cpp */
namespace
{
	enum e_cvar_type : std::uint32_t { type_bool = 0, type_int32 = 3, type_float = 7 };

	struct cvar_slot_t {
		const char* m_name;
		std::uint32_t m_type;
		CConVar* m_convar = nullptr;
		bool m_captured   = false;
		std::uint64_t m_stored = 0;
	};

	cvar_slot_t g_cvars[ ] = {
		{ "r_dof_override", type_bool },
		{ "r_depth_of_field", type_int32 },
		{ "r_dof_override_near_blurry", type_float },
		{ "r_dof_override_near_crisp", type_float },
		{ "r_dof_override_far_crisp", type_float },
		{ "r_dof_override_far_blurry", type_float },
		{ "r_dof_override_tilt_to_ground", type_float },
		{ "r_dof2_radiusscale", type_float },
		{ "r_dof2_maxblursize", type_float },
	};
	enum e_slot { s_override, s_enable, s_near_blurry, s_near_crisp, s_far_crisp, s_far_blurry, s_tilt, s_radius, s_max_blur, s_count };
	static_assert( std::size( g_cvars ) == s_count );

	bool g_looked = false;

	void look_up( )
	{
		if ( g_looked || !Interfaces::pConVar )
			return;
		g_looked = true;
		for ( cvar_slot_t& slot : g_cvars ) {
			CConVar* const convar = Interfaces::pConVar->GetConVar( slot.m_name );
			if ( convar && convar->nType == slot.m_type )
				slot.m_convar = convar;
			else
				MESSAGE_ERROR( "[f_world] dof: %s %s ( type %u, want %u )", slot.m_name, convar ? "wrong type" : "missing",
				               convar ? convar->nType : 0u, slot.m_type );
		}
	}

	CVarValue* capture( const e_slot s )
	{
		cvar_slot_t& slot = g_cvars[ s ];
		if ( !slot.m_convar )
			return nullptr;
		if ( !slot.m_captured ) {
			std::memcpy( &slot.m_stored, &slot.m_convar->value, sizeof( slot.m_stored ) );
			slot.m_captured = true;
		}
		return &slot.m_convar->value;
	}

	void set_bool( const e_slot s, const bool v )
	{
		if ( CVarValue* value = capture( s ) )
			value->i1 = v;
	}
	void set_int( const e_slot s, const int v )
	{
		if ( CVarValue* value = capture( s ) )
			value->i32 = v;
	}
	void set_float( const e_slot s, const float v )
	{
		if ( CVarValue* value = capture( s ) )
			value->fl = v;
	}

	void restore( )
	{
		for ( cvar_slot_t& slot : g_cvars ) {
			if ( !slot.m_captured || !slot.m_convar )
				continue;
			std::memcpy( &slot.m_convar->value, &slot.m_stored, sizeof( slot.m_stored ) );
			slot.m_captured = false;
		}
	}
}

void n_world::dof_update( const bool restore_only )
{
	if ( restore_only || !GET_VARIABLE( g_variables.m_engine_dof, bool ) ) {
		restore( );
		return;
	}
	look_up( );

	/* keep blurry < crisp <= crisp < blurry: equal ends = zero-width CoC ramp ( assumed divide in dof2 shader, not verified ) */
	const float near_crisp  = GET_VARIABLE( g_variables.m_engine_dof_near_crisp, float );
	const float near_blurry = ( std::min )( GET_VARIABLE( g_variables.m_engine_dof_near_blurry, float ), near_crisp - 1.f );
	const float far_crisp   = ( std::max )( GET_VARIABLE( g_variables.m_engine_dof_far_crisp, float ), near_crisp );
	const float far_blurry  = ( std::max )( GET_VARIABLE( g_variables.m_engine_dof_far_blurry, float ), far_crisp + 1.f );

	set_bool( s_override, true );
	set_int( s_enable, 1 );
	set_float( s_near_blurry, near_blurry );
	set_float( s_near_crisp, near_crisp );
	set_float( s_far_crisp, far_crisp );
	set_float( s_far_blurry, far_blurry );
	set_float( s_tilt, GET_VARIABLE( g_variables.m_engine_dof_tilt, float ) );
	set_float( s_radius, GET_VARIABLE( g_variables.m_engine_dof_radius_scale, float ) );
	set_float( s_max_blur, GET_VARIABLE( g_variables.m_engine_dof_max_blur, float ) );
}
