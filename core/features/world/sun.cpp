#include "world_internal.h"
#include "vp_sky.h"

#include <algorithm>
#include <cmath>
#include <cstring>

/* botox sun_angle ( cl_csm_rot_* ): CS2 turns the map's C_LightEnvironmentEntity instead. angles go in the way a network
   update would: CGameSceneNode m_angRotation, then node vtable[25] ( client 0x1809fa370, ( node, relatch ) ) copies it to the
   wrapped local angles, rebuilds m_nodeToWorld and fires the transform-changed vfunc [15] the light follows */
namespace
{
	struct sun_state_t {
		C_BaseEntity* m_entity = nullptr;
		int m_index            = -1;
		float m_next_search    = 0.f;
		bool m_captured        = false;
		Vector3D m_stored{ };
		float m_drift = 0.f, m_last = 0.f;
	};
	sun_state_t g_sun{ };

	struct shadow_cvar_t {
		CConVar* m_convar = nullptr;
		bool m_captured   = false, m_float = false;
		float m_stored    = 0.f;
	};
	shadow_cvar_t g_shadow{ };

	std::uint32_t angle_offset( )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "CGameSceneNode", "m_angRotation" );
		return offset;
	}

	C_BaseEntity* find_light( int& index )
	{
		const int highest = EntitySystem::GetHighestEntityIndex( );
		for ( int i = 1; i <= highest; i++ ) {
			C_BaseEntity* entity = EntitySystem::GetEntityByIndex( i );
			if ( !entity )
				continue;
			const CSchemaClassBinding* binding = entity->GetSchemaClassBinding( );
			if ( binding && binding->szName && !std::strcmp( binding->szName, "C_LightEnvironmentEntity" ) ) {
				index = i;
				return entity;
			}
		}
		return nullptr;
	}

	bool write_angles( C_BaseEntity* entity, const Vector3D& angles )
	{
		__try {
			CGameSceneNode* node = entity->GetSceneNode( );
			if ( !node )
				return false;
			*reinterpret_cast< Vector3D* >( reinterpret_cast< std::uintptr_t >( node ) + angle_offset( ) ) = angles;
			Utils::Memory::CallVMT< void >( node, 25, true );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool read_angles( C_BaseEntity* entity, Vector3D& out )
	{
		__try {
			CGameSceneNode* node = entity->GetSceneNode( );
			if ( !node )
				return false;
			out = *reinterpret_cast< Vector3D* >( reinterpret_cast< std::uintptr_t >( node ) + angle_offset( ) );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* csm_max_shadow_dist_override = cl_csm_max_shadow_dist; float type taken from viewmodel_fov ( float convar ) */
	void shadow_distance( const bool enabled, const float distance )
	{
		if ( !g_shadow.m_convar && Interfaces::pConVar ) {
			g_shadow.m_convar     = Interfaces::pConVar->GetConVar( "csm_max_shadow_dist_override" );
			const CConVar* ref    = Interfaces::pConVar->GetConVar( "viewmodel_fov" );
			g_shadow.m_float      = g_shadow.m_convar && ref && g_shadow.m_convar->nType == ref->nType;
		}
		if ( !g_shadow.m_convar || !g_shadow.m_float )
			return;

		if ( !enabled || distance <= 0.f ) {
			if ( g_shadow.m_captured ) {
				g_shadow.m_convar->value.fl = g_shadow.m_stored;
				g_shadow.m_captured         = false;
			}
			return;
		}
		if ( !g_shadow.m_captured ) {
			g_shadow.m_stored   = g_shadow.m_convar->value.fl;
			g_shadow.m_captured = true;
		}
		g_shadow.m_convar->value.fl = distance;
	}

	void restore_light( )
	{
		if ( g_sun.m_captured && g_sun.m_entity && EntitySystem::GetEntityByIndex( g_sun.m_index ) == g_sun.m_entity )
			write_angles( g_sun.m_entity, g_sun.m_stored );
		g_sun.m_captured = false;
	}
}

void n_world::sun_update( const bool restore )
{
	/* vp sky: live orb "move shadows too" turns the light too, sun angle off or on */
	Vector3D orb{ };
	const bool orb_light = !restore && n_vp_sky::orb_light_angles( orb );
	const bool user      = !restore && GET_VARIABLE( g_variables.m_sun_angle, bool );
	const bool enabled   = ( user || orb_light ) && angle_offset( ) && local_pawn( );
	shadow_distance( enabled && user, GET_VARIABLE( g_variables.m_sun_angle_shadow_distance, float ) );

	if ( !enabled ) {
		restore_light( );
		g_sun.m_drift = 0.f;
		return;
	}

	if ( g_sun.m_entity && EntitySystem::GetEntityByIndex( g_sun.m_index ) != g_sun.m_entity ) {
		g_sun.m_entity   = nullptr;
		g_sun.m_captured = false;
	}

	const float now = n_world::now( );
	if ( !g_sun.m_entity ) {
		if ( now < g_sun.m_next_search )
			return;
		g_sun.m_next_search = now + 2.f;
		if ( !( g_sun.m_entity = find_light( g_sun.m_index ) ) )
			return;
	}

	if ( !g_sun.m_captured ) {
		if ( !read_angles( g_sun.m_entity, g_sun.m_stored ) )
			return;
		g_sun.m_captured = true;
	}

	const float delta = now - g_sun.m_last;
	g_sun.m_last      = now;
	const float speed = GET_VARIABLE( g_variables.m_sun_angle_speed, float );
	if ( speed != 0.f && delta > 0.f && delta < 1.f )
		g_sun.m_drift = std::fmod( g_sun.m_drift + speed * delta, 360.f );
	else if ( speed == 0.f )
		g_sun.m_drift = 0.f;

	/* base = sun angle, else the map's own. live orb "move shadows too" wins ( amphs patch_sun_light ) */
	Vector3D wanted = user ? Vector3D( GET_VARIABLE( g_variables.m_sun_angle_pitch, float ),
	                                   std::fmod( GET_VARIABLE( g_variables.m_sun_angle_yaw, float ) + g_sun.m_drift, 360.f ),
	                                   GET_VARIABLE( g_variables.m_sun_angle_roll, float ) )
	                       : g_sun.m_stored;
	if ( orb_light )
		wanted = Vector3D( orb.x, orb.y, wanted.z );

	Vector3D current{ };
	if ( read_angles( g_sun.m_entity, current ) && ( current.x != wanted.x || current.y != wanted.y || current.z != wanted.z ) )
		write_angles( g_sun.m_entity, wanted );
}

/* the light dies with the level, nothing to put back */
void n_world::sun_level_shutdown( )
{
	g_sun = { };
	shadow_distance( false, 0.f );
}
