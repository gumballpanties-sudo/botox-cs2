#pragma once
#include "preview_pose.h"

struct ID3D11ShaderResourceView;
struct ImDrawList;
struct ImDrawCmd;

/* menu esp preview agent drawn by us: tm_phoenix + ak-47 ( preview_model_data.h ) playing the t main menu rifle idles
   ( preview_anim_data.h ), own d3d11 targets, the enemy chams layers imitated in our shader. no game scene, no game pose */
namespace n_preview_model
{
	inline constexpr int k_joints = 86;

	struct pose_t {
		n_preview_pose::bone_t bones[ k_joints ];
	};

	/* game bone name of our joint j ( 0..k_joints ) */
	const char* joint_name( int j );
	int joint_parent( int j ); // -1 = root, always lower than j

	/* bind pose ( t-pose ), the fallback when no agent was ever seen */
	pose_t bind_pose( );

	/* any thread: agent-space pose at a clock in ms ( idle -> fidget -> idle .. loop, crossfaded ) */
	pose_t pose_at( unsigned long long ms );

	/* render thread: [ 0 ] visible chams, [ 1 ] occluded chams ( nullptr = no occluded layer ), [ 2 ] plain opaque silhouette ( glow shape ).
	   view_proj = n_preview_proj::front_camera of the same aspect. false = no device / shader yet */
	bool render( unsigned int width, unsigned int height, const pose_t& pose, const float view_proj[ 4 ][ 4 ], const float eye[ 3 ], ID3D11ShaderResourceView* out[ 3 ] );

	/* render thread, ImDrawList callback before AddImage of a target ( then ImDrawCallback_ResetRenderState ): targets hold premultiplied
	   colour, straight alpha blending would darken it again */
	void premultiplied_blend( const ImDrawList*, const ImDrawCmd* );

	/* render thread, unload; nothing is built again after it */
	void release( );
}
