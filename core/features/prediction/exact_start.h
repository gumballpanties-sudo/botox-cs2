#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

// Online any prediction error (any field, any predicted entity) makes client PostNetworkDataReceived (0x180be3450) drop every
// predicted slot and run the cmds again from the snapshot, which is rounded: velocity to 1/32 u/s (server.dll 0x180685b20: 20
// bits, -16384 .. 16384), origin = Snap() of the exact one. The server goes on from its exact state, and a surf catch hangs on far less than
// that. So each movement piece's first start is kept, and a later run of it that starts within the rounding gets it back.
namespace exact_start
{
	constexpr float ORIGIN_STEP = 1.23e-4f;   // one grid step
	constexpr float VELOCITY_STEP = 0.0168f;  // half a step + the encoder's own float error (0.0166 over -600 .. 600)
	constexpr float REST_STEP = 1.f / 64.f;   // m_flAccumulatedJumpError: anything z rounding leaves
	constexpr int COMMANDS = 128, PIECES = 24;

	struct Start
	{
		float Origin[3] = {}, Velocity[3] = {};
		float Rest = 0.f;
	};

	enum class Seen
	{
		First,    // never run from here: kept
		Same,
		PutBack,  // start = the exact one again
		Elsewhere,// the cmd ran before, from nowhere near: a real misprediction
		WentOn    // goes on bit for bit from the last piece's end: left alone
	};

	inline float Off(const float a[3], const float b[3])
	{
		return std::fmax(std::fabs(a[0] - b[0]), std::fmax(std::fabs(a[1] - b[1]), std::fabs(a[2] - b[2])));
	}

	// tier0 0x15c640 on the server's velocity parameters
	inline float NetVelocity(float v)
	{
		return v == 0.f ? 0.f : static_cast<float>(-16384.0 + std::floor((v + 16384.0) * 31.99996948242 + 0.5) * (32768.0 / 1048575.0));
	}

	// client 0x1809f24e0 = server 0x180c09620: the node's networked m_vecOrigin made of the exact abs one, per axis (cell 1024,
	// max coord 16384; float ops in the game's order). Changes (-512, 0) onto 2^-14 and the top 1/32 of every cell.
	inline float Snap(float x)
	{
		if (!(std::fabs(x) < 1e9f))
			return x;
		int cell = x < 0.f ? static_cast<int>(16384.f + x) / 1024 : 16 + static_cast<int>(x) / 1024;
		cell = cell < 0 ? 0 : cell > 31 ? 31 : cell;
		const int base = 1024 * cell - 16384;
		const float whole = static_cast<float>(base < 0 ? -base : base);
		float off = x >= 0.f ? x - whole : whole + x;
		off = 0.f > off ? 0.f : off;
		off = 1024.f < off ? 1024.f : off;
		off = 1023.96875f < off ? 1023.96875f : off;
		return static_cast<float>(base) + off;
	}

	enum class Link { None, Exact, PutBack, Broken };

	// A tick's first start against the end it goes on from. The client hands over the node's snapped copy of that end, the
	// server its exact abs: each axis that is Snap(end) gets the end back. Per axis: an air duck moves z 9 between ticks, x / y
	// still go on. Origin only (SetupMove puts velocity on the net lattice on both sides). Broken = some axis went elsewhere.
	inline Link Continue(const float end[3], float origin[3])
	{
		if (!std::memcmp(end, origin, 12))
			return Link::Exact;
		bool broken = false;
		for (int k = 0; k < 3; ++k)
		{
			const float snapped = Snap(end[k]);
			if (!std::memcmp(&end[k], &origin[k], 4))
				continue;
			if (std::memcmp(&snapped, &origin[k], 4))
				broken = true;
			else
				origin[k] = end[k];
		}
		return broken ? Link::Broken : Link::PutBack;
	}

	// the newest piece end; only the next label goes on from it (a run from a snapshot starts at an older one: the Book's)
	struct Chain
	{
		float End[3] = {};
		uint32_t Label = 0;
		int Pieces = 0;
		bool Have = false;

		Link Start(uint32_t label, float origin[3]) const
		{
			return Have && label == Label + 1 ? Continue(End, origin) : Link::None;
		}

		// pieces: of this run so far; a shorter run of the same label (a later pass, mid-tick) never replaces the full one
		void Ended(uint32_t label, const float end[3], int pieces = 1 << 30)
		{
			if (Have && label == Label && pieces < Pieces)
				return;
			Pieces = pieces;
			Label = label;
			std::memcpy(End, end, 12);
			Have = true;
		}
	};

	enum : int { NOT_ORIGIN_X = 1, NOT_ORIGIN_Y = 2, NOT_ORIGIN_Z = 4, NOT_VELOCITY = 8, NOT_REST = 16 };

	// what the net's rounding alone can NOT have made of `known` (0 = all of it can): origin = Snap(known) or kept,
	// velocity onto its encoded value or kept (12-13 log: a run again keeps the client's own velocity), rest (never sent) kept
	inline int NetRounding(const Start& known, const Start& got)
	{
		int mask = 0;
		for (int k = 0; k < 3; ++k)
		{
			if (got.Origin[k] != known.Origin[k] && got.Origin[k] != Snap(known.Origin[k]))
				mask |= NOT_ORIGIN_X << k;
			if (got.Velocity[k] != known.Velocity[k] && std::fabs(got.Velocity[k] - NetVelocity(known.Velocity[k])) > 1e-4f)
				mask |= NOT_VELOCITY;
		}
		return got.Rest == known.Rest ? mask : mask | NOT_REST;
	}

	class Book
	{
	public:
		// nearest: the kept start a put back / misprediction is measured against
		Seen Check(uint32_t command, Start& start, Start* nearest = nullptr)
		{
			Page& page = Pages[command % COMMANDS];
			const bool nextPiece = command == Last;
			Last = command;
			if (page.Command != command)
			{
				page.Command = command;
				page.Count = 0;
			}
			for (int i = 0; i < page.Count; ++i)
				if (!std::memcmp(&page.Starts[i], &start, sizeof(Start)))
					return Seen::Same;
			// newest first: after a real misprediction the older ones are wrong
			int closest = -1;
			float closestOff = INFINITY;
			for (int i = page.Count - 1; i >= 0; --i)
			{
				const Start& known = page.Starts[i];
				const float origin = Off(known.Origin, start.Origin), velocity = Off(known.Velocity, start.Velocity);
				// per axis: within a step, or the node's snapped copy of it (cell tops snap up to 1/32)
				bool kept = true;
				for (int k = 0; k < 3; ++k)
					kept = kept && (std::fabs(known.Origin[k] - start.Origin[k]) <= ORIGIN_STEP || start.Origin[k] == Snap(known.Origin[k]));
				if (kept && velocity <= VELOCITY_STEP && std::fabs(known.Rest - start.Rest) <= REST_STEP)
				{
					if (nearest)
						*nearest = known;
					start = known;
					return Seen::PutBack;
				}
				if (origin + velocity * (1.f / 64.f) < closestOff)
				{
					closestOff = origin + velocity * (1.f / 64.f);
					closest = i;
				}
			}
			if (nearest)
				*nearest = closest >= 0 ? page.Starts[closest] : start;
			if (page.Count >= PIECES)
				return Seen::Same;
			page.Starts[page.Count++] = start;
			return page.Count == 1 || nextPiece ? Seen::First : Seen::Elsewhere;
		}

		// Every piece the engine runs. One that goes on bit for bit from the end of the last one of the same cmd had nothing
		// rounding it in between: a start kept from another run of the cmd (a version its later passes changed) is not it.
		Seen Piece(uint32_t command, Start& start, Start* nearest = nullptr)
		{
			if (HaveEnd && command == EndCommand && !std::memcmp(&start, &End, sizeof(Start)))
				return Seen::WentOn;
			return Check(command, start, nearest);
		}

		void Ended(uint32_t command, const Start& end)
		{
			EndCommand = command;
			End = end;
			HaveEnd = true;
		}

	private:
		struct Page
		{
			uint32_t Command = 0;
			int Count = 0;
			Start Starts[PIECES];
		};
		Page Pages[COMMANDS];
		uint32_t Last = 0;
		Start End;
		uint32_t EndCommand = 0;
		bool HaveEnd = false;
	};
}
