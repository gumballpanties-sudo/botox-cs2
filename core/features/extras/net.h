#pragma once
#include "extras.h"

/* botox network + typing bubbles ( f_extras ).
   wire format kept from csgo botox_net.h ( MAGIC 0xB07C, VERSION 2 ): a packet rides the 5 u32
   CMsgVoiceAudio scalar fields a server relays verbatim ( xuid lo/hi, sequence_bytes, section_number,
   uncompressed_sample_offset ). CS2 field layout is identical ( see offsets_f_extras.md ), but CS2 has
   no net-message send/receive infra in this project, so the transport is BLOCKED ( report ). */

namespace n_extras_net
{
	/* typing bubbles ( typing_bubbles.cpp ): snapshot on game thread, draw on render thread */
	void bubbles_paint( );
	void bubbles_render( ImDrawList* list );
	void bubbles_reset( );

	/* own chat open in third person. BLOCKED: no verifiable CS2 chat-open signal in this project */
	bool local_typing( );
}
