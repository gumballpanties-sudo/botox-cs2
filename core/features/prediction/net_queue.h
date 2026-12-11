#pragma once

// pure parts of the high ping cmd queue (prediction.cpp); tools\net_queue_check.bat runs them offline
namespace net_queue
{
	struct Hold
	{
		bool Applied = false;
		float User = 0.f; // the queue length the user / cl_net_buffer_ticks set
		float Set = 0.f;  // what we last wrote
	};

	// the value to write while holding at least `ticks`: never below the user's own value, and a value the game wrote since our
	// last write (the user changed cl_net_buffer_ticks) becomes the user's value
	inline float Take(Hold& hold, float value, float ticks)
	{
		if (!hold.Applied || value != hold.Set)
			hold.User = value;
		hold.Applied = true;
		hold.Set = hold.User > ticks ? hold.User : ticks;
		return hold.Set;
	}

	// the value to write when letting go: the user's, unless the game wrote its own meanwhile
	inline float Release(Hold& hold, float value)
	{
		hold.Applied = false;
		return value == hold.Set ? hold.User : value;
	}

	// the first acked cmd not looked at yet: start after `executed` on the first look, a reconnect (numbers went back) or a stall
	// of more than 128 cmds
	inline int FirstUnchecked(int lastChecked, int executed)
	{
		return executed < lastChecked || executed - lastChecked > 128 ? executed + 1 : lastChecked + 1;
	}

	// levels 0..2 = queue ticks (server min queue cap 2); 3..5 = extra cl_tickpacket_recvmargin_desired on top of queue 2. The
	// client clock aims the earliest arrival at queue/64 + margin, the server trims only past cq_buffer_bloat_msecs_max (150 ms
	// = 10 ticks, engine2 0x180004e60 / server 0x180ecc6e0): 31 + 5 + 60 ms leaves 3 ticks for bursts
	// cvar types we read / write as a number (lua_api e_cvar_type: 3 int32, 4 uint32, 7 float, 8 double). 12-10 log:
	// cl_tickpacket_recvmargin_desired is not a float, the float-only check left levels 3..5 writing nothing
	inline bool NumberType(unsigned type)
	{
		return type == 3 || type == 4 || type == 7 || type == 8;
	}

	// 12-11 log (ping 58, margin found at last): level 3 = 0.17 % substitutes, 40 / 65 ms = 1.25 % with the client clock hunting
	// (57..70 cmds/s, 147 of 248 there) and its own substitutes kept it at 5. Cap 3 until a deeper margin shows a gain
	constexpr int MAX_LEVEL = 3;
	constexpr float BASE_MARGIN_MS = 5.f; // engine default

	inline int QueueTicks(int level)
	{
		return level < 2 ? level : 2;
	}

	inline float MarginMs(int level)
	{
		constexpr float extra[MAX_LEVEL + 1] = { 0.f, 0.f, 0.f, 15.f };
		return BASE_MARGIN_MS + extra[level < 0 ? 0 : level > MAX_LEVEL ? MAX_LEVEL : level];
	}

	// fewer cmds than server ticks (game minimized = 43/s, 13:56 log; low fps) starves the queue at any depth: not the network.
	// judged per substituted cmd: ms between the cmd 8 before it and it being made, 0 = unknown. A span over 2 s = stale ring
	// slot (reconnect restarts numbers), not a slow client: minimized still makes a cmd every ~23 ms
	inline bool CmdPaceOk(unsigned long long madeMs, unsigned long long made8BeforeMs)
	{
		if (!madeMs || !made8BeforeMs || madeMs < made8BeforeMs || madeMs - made8BeforeMs > 2000)
			return true;
		return (madeMs - made8BeforeMs) * 56 <= 8 * 1000; // >= 56 cmds/s
	}

	// automatic level: up at once, down one step per quiet window; a step down that
	// substitutes undo within the window doubles it (19:17-19:25 log: 2 -> 1 at ping 59 came back 3-34 s later, 3 times)
	struct Auto
	{
		int Level = 0;
		double LastRaise = -1e9;   // s
		double LastTrouble = -1e9; // s: last raise or substitute
		double LastDrop = -1e9;    // s
		double Quiet = 60.0;       // s
	};

	// round trip -> ticks: jitter grows with distance; 1 tick = 15.6 ms on top of the engine's 5 ms margin
	inline int PingTier(int ping)
	{
		return ping >= 80 ? 2 : ping >= 35 ? 1 : 0;
	}

	inline int Step(Auto& a, double now, int ping, bool substituted)
	{
		int want = PingTier(ping);
		if (substituted)
		{
			a.LastTrouble = now;
			// after a raise the client clock needs a few seconds to build the deeper queue: substitutes then are not new trouble
			if (now - a.LastRaise >= 5.0 && a.Level + 1 > want)
				want = a.Level + 1;
		}
		if (want > MAX_LEVEL)
			want = MAX_LEVEL;
		if (want > a.Level)
		{
			if (substituted && now - a.LastDrop < a.Quiet)
				a.Quiet = a.Quiet * 2.0 < 960.0 ? a.Quiet * 2.0 : 960.0;
			a.Level = want;
			a.LastRaise = a.LastTrouble = now;
		}
		else if (want < a.Level && now - a.LastTrouble >= a.Quiet)
		{
			--a.Level;
			a.LastTrouble = a.LastDrop = now;
		}
		return a.Level;
	}
}
