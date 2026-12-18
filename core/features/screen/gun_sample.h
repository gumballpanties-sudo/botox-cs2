#pragma once
#include <iterator>

/* one viewmodel arms update for true motion blur ( camera.cpp arms motion hook -> motion_blur.cpp ). POD only: camera.cpp has windows min / max macros */
namespace n_motion_blur_math
{
	/* bones the streak needs, found by name: the arms model also carries a whole frozen body ( head, legs, feet ), and the live order is not the file's.
	   [ 0 ] = root, never animated. every gun hangs on "wpn" */
	inline constexpr const char* k_gun_bone_names[] = { "root_motion",       "wpn",               "hand_L",           "hand_R",      "finger_middle_1_L",
		                                                "finger_middle_1_R", "finger_thumb_1_L", "finger_thumb_1_R", "arm_lower_L", "arm_lower_R" };
	inline constexpr int k_gun_bones = static_cast< int >( std::size( k_gun_bone_names ) );

	struct gun_bone_t {
		bool m_ready = false;
		float m_pos[ 3 ]{ };
		float m_quat[ 4 ]{ 0.f, 0.f, 0.f, 1.f }; /* x y z w */
	};

	struct gun_sample_t {
		double m_time = 0.0;
		/* the camera the arms were placed from and the pose placed now ( hook in / out ) */
		float m_camera_origin[ 3 ]{ }, m_camera_angles[ 3 ]{ };
		float m_arms_origin[ 3 ]{ }, m_arms_angles[ 3 ]{ };
		/* arms node pose now and the pose the hook placed last time = the one the bones below were built on, with
		   whatever the game adds after the hook ( viewmodel offset, ironsight ) inside them. no last pose = node pose */
		float m_node_origin[ 3 ]{ }, m_node_angles[ 3 ]{ };
		float m_built_origin[ 3 ]{ }, m_built_angles[ 3 ]{ };
		bool m_have_built = false;
		/* changes = history dropped. gun = active weapon handle: one arms model serves every gun */
		const void* m_model = nullptr;
		unsigned m_gun      = 0xFFFFFFFFu;
		gun_bone_t m_bones[ k_gun_bones ]{ };
	};

	/* unit quaternion x y z w -> its axes. false = not a rotation */
	inline bool quat_axes( const float q[ 4 ], float axis[ 3 ][ 3 ] )
	{
		const float x = q[ 0 ], y = q[ 1 ], z = q[ 2 ], w = q[ 3 ];
		const float n = x * x + y * y + z * z + w * w;
		if ( !( n > 0.98f && n < 1.02f ) )
			return false;
		axis[ 0 ][ 0 ] = 1.f - 2.f * ( y * y + z * z );
		axis[ 0 ][ 1 ] = 2.f * ( x * y + w * z );
		axis[ 0 ][ 2 ] = 2.f * ( x * z - w * y );
		axis[ 1 ][ 0 ] = 2.f * ( x * y - w * z );
		axis[ 1 ][ 1 ] = 1.f - 2.f * ( x * x + z * z );
		axis[ 1 ][ 2 ] = 2.f * ( y * z + w * x );
		axis[ 2 ][ 0 ] = 2.f * ( x * z + w * y );
		axis[ 2 ][ 1 ] = 2.f * ( y * z - w * x );
		axis[ 2 ][ 2 ] = 1.f - 2.f * ( x * x + y * y );
		return true;
	}
}
