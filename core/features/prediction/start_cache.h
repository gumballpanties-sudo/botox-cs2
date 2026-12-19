#pragma once
#include <cstddef>
#include <cstdint>

// pure parts of the trial start cache (run_command_trial.cpp); tools\start_cache_check.bat runs them offline
namespace start_cache
{
	// FUN_18078a560
	inline bool IsPointer(uint64_t value)
	{
		const uint64_t high = value >> 32;
		return high >= 0x10 && high <= 0x7fff;
	}

	// velocity / view offset tails ( from field + 0x28 ): field + 0x98 bits 3-4 = var is in the game's interpolation list, keep live.
	// Put back clear = the pawn's destructor leaves its entry, purecall on the next map load ( 12-18 )
	inline uint64_t LiveBits(size_t i, bool pointersOnly)
	{
		return pointersOnly && i == 0x70 / 8 ? 0x18 : 0;
	}

	// FUN_180789da0, the block restore: 8 bytes at a time, never a pointer (in data or in memory) and never the 3 values after
	// one unless pointersOnly, never [skipFrom, skipTo). The services own vectors: a pointer written back is freed memory.
	inline void Write(uint64_t* at, const uint64_t* data, size_t count, size_t skipFrom, size_t skipTo, bool pointersOnly)
	{
		int skip = 0;
		for (size_t i = 0; i < count; ++i)
		{
			if (IsPointer(data[i]) || IsPointer(at[i]))
			{
				skip = pointersOnly ? 0 : 3;
				continue;
			}
			if (skip)
			{
				--skip;
				continue;
			}
			if (i * 8 < skipTo && i * 8 + 8 > skipFrom)
				continue;
			const uint64_t live = LiveBits(i, pointersOnly);
			const uint64_t value = (data[i] & ~live) | (at[i] & live);
			if (at[i] != value)
				at[i] = value;
		}
	}

	// equal in every value Write would touch
	inline bool Same(const uint64_t* a, const uint64_t* b, size_t count, size_t skipFrom, size_t skipTo, bool pointersOnly)
	{
		int skip = 0;
		for (size_t i = 0; i < count; ++i)
		{
			if (IsPointer(a[i]) || IsPointer(b[i]))
			{
				skip = pointersOnly ? 0 : 3;
				continue;
			}
			if (skip)
			{
				--skip;
				continue;
			}
			if (i * 8 < skipTo && i * 8 + 8 > skipFrom)
				continue;
			if ((a[i] ^ b[i]) & ~LiveBits(i, pointersOnly))
				return false;
		}
		return true;
	}
}
