#pragma once
#include <cstdint>

// CGameEntitySystem +0x10: 64 chunk pointers, 512 identities of 0x70 each, entity pointer at +0 (0 = free slot).
// client-only entities sit at 16384+, so walking every index up to the highest is ~16k calls for a few hundred entities
namespace EntitySlots
{
	constexpr int CHUNKS = 64, PER_CHUNK = 512;
	constexpr uintptr_t STRIDE = 0x70;

	// used slot above index, -1 = none
	inline int Next(const uintptr_t* chunks, int index)
	{
		int at = index < 0 ? 0 : index + 1;
		while (at < CHUNKS * PER_CHUNK)
		{
			const uintptr_t chunk = chunks[at / PER_CHUNK];
			if (!chunk)
			{
				at = (at / PER_CHUNK + 1) * PER_CHUNK;
				continue;
			}
			if (*reinterpret_cast<const uintptr_t*>(chunk + STRIDE * static_cast<uintptr_t>(at % PER_CHUNK)))
				return at;
			++at;
		}
		return -1;
	}
}
