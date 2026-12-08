#pragma once

#include <cstdint>

// Many air moves inside one movement trial (pawsockshook's own). A whole RunCommand trial costs about 120 us, most of it not the
// move: the hook on the game's air move (client.dll, `PreSource1AirMove`, services + move data) lets the caller run the move
// itself again and again from the very same state, each time with another yaw, and put everything back after each. The results
// are the game's own.
namespace AirProbe
{
	struct Result
	{
		float Origin[3]{};
		float Velocity[3]{};
		float Remainder = 0.f; // m_flAccumulatedJumpError
	};

	class Call
	{
	public:
		Call(void* pServices, uint8_t* pMove);
		~Call();

		// the move as the command has it
		const float* Origin() const;
		const float* Velocity() const;
		float Yaw() const;
		float Side() const;      // the sideways move, the maximum speed to the left
		float Forward() const;
		float Remainder() const;
		float FrameTime() const; // less than a tick: the game runs the command in pieces

		// the move with this yaw and -1 / 0 / 1 of the sideways speed
		void Run(float yaw, float left, Result& out);
		// the same move from another start (origin, velocity, remainder), all put back after
		void RunFrom(const float origin[3], const float velocity[3], float remainder, float yaw, float left, Result& out);

		// what the trial itself goes on with
		void Choose(float yaw, float left);

	private:
		void Restore();

		uint8_t* Services = nullptr;
		uint8_t* Move = nullptr;
		uint8_t SavedMove[0x138]{};
		float SavedRemainder = 0.f;
		uint8_t SavedApex[9]{};
		float SideSpeed = 0.f;
		bool Sounds = false;
	};

	using HandlerFn = void (*)(Call& call, void* pContext);

	// the game's air move was found and hooked
	bool Ready();

	// The next trial's own command (not the ones before it) calls the handler in its first air move, or `airMove` air moves later
	// (1: the second piece of a tick cut in two).
	void Arm(HandlerFn handler, void* pContext, int airMove = 0);

	// no call any more. True: the handler was called.
	bool Disarm();

	using AirMoveFn = void(__fastcall*)(void* pServices, uint8_t* pMove);
	inline AirMoveFn oAirMove = nullptr;
	void __fastcall hkAirMove(void* pServices, uint8_t* pMove);
}
