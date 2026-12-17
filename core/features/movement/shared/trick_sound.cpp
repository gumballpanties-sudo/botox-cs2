#include "../movement.h"

#include "../../../config/variables.h"
#include "../../../utils/utils.h"

#include <Windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>

#pragma comment(lib, "winmm.lib")

namespace
{
	constexpr int k_slots = 9; // slot 0 = hit sound, 1.. = tricks
	constexpr std::size_t k_max_clips = 64;
	const wchar_t k_folder[] = L"C:\\botox-cs2\\sounds\\";
	// index 1..4 = [0..3], 5 = custom file, 6..8 = [4..6]
	const wchar_t* const k_builtin[] = { L"arena_switch_press_02.wav", L"button22.wav", L"money_collect_01.wav", L"beep07.wav",
		                                 L"bell1.wav", L"blip1.wav", L"light_power_on_switch_01.wav" };
	constexpr int k_last_index = static_cast<int>(std::size(k_builtin)) + 1;

	struct trick_vars_t { std::uint32_t m_sound, m_volume, m_file; int m_offset; };

	const trick_vars_t& trick_vars(int trick)
	{
		static const trick_vars_t vars[Movement::trick_sound_max] = {
			{ g_variables.m_mv_edge_bug_sound, g_variables.m_mv_edge_bug_sound_volume, g_variables.m_mv_edge_bug_sound_file, 0 },
			{ g_variables.m_mv_pixel_surf_sound, g_variables.m_mv_pixel_surf_sound_volume, g_variables.m_mv_pixel_surf_sound_file, 0 },
			{ g_variables.m_mv_texture_bug_sound, g_variables.m_mv_texture_bug_sound_volume, g_variables.m_mv_texture_bug_sound_file, 0 },
			{ g_variables.m_hit_sound_type, g_variables.m_hit_sound_volume, g_variables.m_hit_sound_custom, 1 },
			{ g_variables.m_mv_head_surf_sound, g_variables.m_mv_head_surf_sound_volume, g_variables.m_mv_head_surf_sound_file, 0 },
			{ g_variables.m_mv_edge_skip_sound, g_variables.m_mv_edge_skip_sound_volume, g_variables.m_mv_edge_skip_sound_file, 0 },
		};
		return vars[trick];
	}

	struct request_t
	{
		bool m_hit = false;
		bool m_warm = false; // load + open only, no sound
		int m_index = 0;
		float m_volume = 1.f;
		std::string m_custom; // utf-8
		ULONGLONG m_asked = 0;
	};

	struct clip_t
	{
		WAVEFORMATEX m_format{};
		std::vector<char> m_data;
		FILETIME m_written{};
	};

	struct slot_t
	{
		HWAVEOUT m_out = nullptr;
		WAVEFORMATEX m_format{};
		WAVEHDR m_header{};
		bool m_prepared = false;
		ULONGLONG m_started = 0;
	};

	// g_lock: queue, custom names, wake handle, thread start / stop
	std::mutex g_lock;
	std::vector<request_t> g_queue;
	std::string g_custom[Movement::trick_sound_max];
	int g_warmed[Movement::trick_sound_max]{}; // index last asked to load
	HANDLE g_wake = nullptr;
	HANDLE g_thread = nullptr;
	std::atomic<bool> g_stop{ false };

	// worker thread only
	std::map<std::wstring, std::unique_ptr<clip_t>> g_clips;
	std::map<std::wstring, FILETIME> g_bad; // failed loads by path, retried once the file changes
	std::set<std::wstring> g_logged;
	slot_t g_slots[k_slots];

	std::string narrow(const std::wstring& wide)
	{
		const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
		std::string out(size > 0 ? size : 0, '\0');
		if (size > 0)
			WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), out.data(), size, nullptr, nullptr);
		return out;
	}

	std::wstring widen(const std::string& utf8)
	{
		const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
		std::wstring out(size > 0 ? size : 0, L'\0');
		if (size > 0)
			MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), out.data(), size);
		return out;
	}

	void log_once(const wchar_t* what, const std::wstring& path)
	{
		if (g_logged.size() < 256 && g_logged.insert(std::wstring(what) + L"|" + path).second)
			MESSAGE_ERROR("[mvfx] sound %s: %s", narrow(what).c_str(), narrow(path).c_str());
	}

	void close_slot(slot_t& slot)
	{
		if (!slot.m_out)
			return;
		if (slot.m_prepared)
		{
			waveOutReset(slot.m_out);
			waveOutUnprepareHeader(slot.m_out, &slot.m_header, sizeof(slot.m_header));
			slot.m_prepared = false;
		}
		waveOutClose(slot.m_out);
		slot.m_out = nullptr;
	}

	void stop_slot(slot_t& slot)
	{
		if (!slot.m_out || !slot.m_prepared)
			return;
		waveOutReset(slot.m_out);
		waveOutUnprepareHeader(slot.m_out, &slot.m_header, sizeof(slot.m_header));
		slot.m_prepared = false;
	}

	bool written_at(const std::wstring& path, FILETIME& out)
	{
		WIN32_FILE_ATTRIBUTE_DATA data{};
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
			return false;
		out = data.ftLastWriteTime;
		return true;
	}

	bool same_time(const FILETIME& a, const FILETIME& b) { return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime; }

	// pcm 8 / 16 / 24 / 32 bit int and 32 bit float ( plain or WAVE_FORMAT_EXTENSIBLE ) -> 16 bit pcm x volume, channels kept, quiet lead cut
	bool load_clip(const std::wstring& path, float volume, clip_t& out)
	{
		FILE* file = nullptr;
		if (_wfopen_s(&file, path.c_str(), L"rb") || !file)
			return false;
		std::vector<char> wav;
		fseek(file, 0, SEEK_END);
		const long size = ftell(file);
		fseek(file, 0, SEEK_SET);
		bool ok = size > 44 && size < (64l << 20);
		if (ok)
		{
			wav.resize(static_cast<std::size_t>(size));
			ok = fread(wav.data(), 1, wav.size(), file) == wav.size();
		}
		fclose(file);
		if (!ok || std::memcmp(wav.data(), "RIFF", 4) || std::memcmp(wav.data() + 8, "WAVE", 4))
			return false;

		int tag = 0, channels = 0, bits = 0, block = 0;
		std::uint32_t rate = 0;
		const auto u16 = [&](std::size_t at) { std::uint16_t v = 0; std::memcpy(&v, wav.data() + at, 2); return static_cast<int>(v); };

		for (std::size_t at = 12; at + 8 <= wav.size();)
		{
			std::uint32_t chunk = 0;
			std::memcpy(&chunk, wav.data() + at + 4, 4);
			const std::size_t body = at + 8, end = (std::min<std::size_t>)(body + chunk, wav.size());

			if (!std::memcmp(wav.data() + at, "fmt ", 4) && chunk >= 16 && body + 16 <= wav.size())
			{
				tag = u16(body);
				channels = u16(body + 2);
				std::memcpy(&rate, wav.data() + body + 4, 4);
				block = u16(body + 12);
				bits = u16(body + 14);
				// WAVE_FORMAT_EXTENSIBLE: the SubFormat guid's first 2 bytes are the real tag
				if (tag == 0xFFFE && chunk >= 40 && body + 26 <= wav.size())
					tag = u16(body + 24);
			}
			else if (!std::memcmp(wav.data() + at, "data", 4) && tag)
			{
				const bool pcm = tag == WAVE_FORMAT_PCM && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
				const bool flt = tag == 3 && bits == 32;
				const int bytes = bits / 8;
				if ((!pcm && !flt) || channels < 1 || channels > 8 || block < bytes * channels || !rate)
					return false;

				const std::size_t frames = (end - body) / static_cast<std::size_t>(block);
				out.m_data.resize(frames * channels * 2);
				for (std::size_t f = 0; f < frames; f++)
					for (int c = 0; c < channels; c++)
					{
						const char* src = wav.data() + body + f * block + static_cast<std::size_t>(c) * bytes;
						float v = 0.f; // -1..1
						if (flt)
						{
							std::memcpy(&v, src, 4);
							if (!std::isfinite(v))
								v = 0.f;
						}
						else if (bits == 8)
							v = (static_cast<float>(static_cast<unsigned char>(src[0])) - 128.f) / 128.f;
						else
						{
							std::int32_t s = 0;
							std::memcpy(reinterpret_cast<char*>(&s) + (4 - bytes), src, bytes); // left-aligned, sign kept by the shift below
							v = static_cast<float>(s) / 2147483648.f;
						}
						const std::int16_t sample = static_cast<std::int16_t>(std::clamp(v * volume * 32768.f, -32768.f, 32767.f));
						std::memcpy(out.m_data.data() + (f * channels + c) * 2, &sample, 2);
					}

				// a quiet lead is heard as delay ( ebsound.wav: 90 ms ): start 3 ms before the first sample over 8 % of the peak
				const auto level = [&](std::size_t i) { std::int16_t s = 0; std::memcpy(&s, out.m_data.data() + i * 2, 2); return std::abs(static_cast<int>(s)); };
				const std::size_t samples = out.m_data.size() / 2;
				int peak = 0;
				for (std::size_t i = 0; i < samples; i++)
					peak = (std::max)(peak, level(i));
				std::size_t first = 0;
				while (first < samples && level(first) * 100 < peak * 8)
					first++;
				const std::size_t frame = first / channels, back = rate * 3 / 1000;
				if (frame > back && frame < frames)
					out.m_data.erase(out.m_data.begin(), out.m_data.begin() + (frame - back) * channels * 2);

				out.m_format = {};
				out.m_format.wFormatTag = WAVE_FORMAT_PCM;
				out.m_format.nChannels = static_cast<WORD>(channels);
				out.m_format.nSamplesPerSec = rate;
				out.m_format.wBitsPerSample = 16;
				out.m_format.nBlockAlign = static_cast<WORD>(channels * 2);
				out.m_format.nAvgBytesPerSec = rate * channels * 2;
				return !out.m_data.empty();
			}
			at = body + chunk + (chunk & 1);
		}
		return false;
	}

	const clip_t* clip_for(const std::wstring& path, float volume)
	{
		FILETIME written{};
		if (!written_at(path, written))
		{
			log_once(L"missing (drop the .wav in C:\\botox-cs2\\sounds)", path);
			return nullptr;
		}
		if (const auto bad = g_bad.find(path); bad != g_bad.end() && same_time(bad->second, written))
			return nullptr;

		const std::wstring key = path + L"|" + std::to_wstring(static_cast<int>(volume * 100.f + 0.5f));
		const auto it = g_clips.find(key);
		if (it != g_clips.end() && same_time(it->second->m_written, written))
			return it->second.get();

		// a reload or a full cache frees buffers a slot may be playing
		if (it != g_clips.end() || g_clips.size() >= k_max_clips)
		{
			for (slot_t& slot : g_slots)
				stop_slot(slot);
			if (g_clips.size() >= k_max_clips)
				g_clips.clear();
			else
				g_clips.erase(it);
		}

		auto clip = std::make_unique<clip_t>();
		clip->m_written = written;
		if (!load_clip(path, volume, *clip))
		{
			g_bad[path] = written;
			log_once(L"not a pcm / float wav", path);
			return nullptr;
		}
		g_bad.erase(path);
		return (g_clips[key] = std::move(clip)).get();
	}

	bool open_slot(slot_t& slot, const clip_t& clip, const std::wstring& path)
	{
		if (slot.m_out && std::memcmp(&slot.m_format, &clip.m_format, sizeof(WAVEFORMATEX)))
			close_slot(slot);
		if (slot.m_out)
			return true;
		if (waveOutOpen(&slot.m_out, WAVE_MAPPER, &clip.m_format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
		{
			slot.m_out = nullptr;
			log_once(L"waveOutOpen failed", path);
			return false;
		}
		slot.m_format = clip.m_format;
		return true;
	}

	// trick slots overlap; the hit sound restarts its own slot
	slot_t& pick_slot(const clip_t& clip, bool hit)
	{
		if (hit)
			return g_slots[0];
		// free + open in this format ( no open = no wait ), free + closed, free, oldest
		const auto rank = [&](const slot_t& slot)
		{
			if (slot.m_prepared && !(slot.m_header.dwFlags & WHDR_DONE))
				return 3;
			return !slot.m_out ? 1 : std::memcmp(&slot.m_format, &clip.m_format, sizeof(WAVEFORMATEX)) ? 2 : 0;
		};
		return *std::min_element(std::begin(g_slots) + 1, std::end(g_slots), [&](const slot_t& a, const slot_t& b)
		{
			const int ra = rank(a), rb = rank(b);
			return ra != rb ? ra < rb : ra == 3 && a.m_started < b.m_started;
		});
	}

	bool play_clip(slot_t& slot, const clip_t& clip, const std::wstring& path)
	{
		stop_slot(slot);
		if (!open_slot(slot, clip, path))
			return false;

		slot.m_header = {};
		slot.m_header.lpData = const_cast<char*>(clip.m_data.data());
		slot.m_header.dwBufferLength = static_cast<DWORD>(clip.m_data.size());
		slot.m_prepared = waveOutPrepareHeader(slot.m_out, &slot.m_header, sizeof(slot.m_header)) == MMSYSERR_NOERROR;
		slot.m_started = GetTickCount64();
		if (slot.m_prepared && waveOutWrite(slot.m_out, &slot.m_header, sizeof(slot.m_header)) == MMSYSERR_NOERROR)
			return true;
		close_slot(slot);
		log_once(L"waveOutWrite failed", path);
		return false;
	}

	void handle(const request_t& request)
	{
		std::wstring path;
		if (request.m_index == 5)
		{
			path = widen(request.m_custom);
			if (path.empty())
				return;
			const bool absolute = path.size() > 2 && (path[1] == L':' || (path[0] == L'\\' && path[1] == L'\\'));
			if (!absolute)
				path = k_folder + path;
		}
		else
			path = std::wstring(k_folder) + k_builtin[request.m_index < 5 ? request.m_index - 1 : request.m_index - 2];

		if (const clip_t* clip = clip_for(path, request.m_volume))
		{
			slot_t& slot = pick_slot(*clip, request.m_hit);
			if (request.m_warm)
			{
				open_slot(slot, *clip, path);
				return;
			}
			// device lost: the slot got closed, the 2nd try opens it on the new device
			if (!play_clip(slot, *clip, path) && !play_clip(slot, *clip, path))
				return;
			const int late = static_cast<int>(GetTickCount64() - request.m_asked);
			if (late > 40)
				MESSAGE_INFO("[mvfx] sound late: %d ms from ask to play, %s", late, narrow(path).c_str());
			if (g_logged.size() < 256 && g_logged.insert(L"played|" + path).second)
				MESSAGE_INFO("[mvfx] sound first play: %s ( %s )", narrow(path).c_str(), request.m_hit ? "hit slot" : "trick slot");
		}
	}

	DWORD WINAPI worker(LPVOID)
	{
		// the game keeps every core busy: at normal priority a sound waited up to 1 s for this thread
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
		while (!g_stop.load())
		{
			WaitForSingleObject(g_wake, INFINITE);

			std::vector<request_t> work;
			{
				std::lock_guard lock(g_lock);
				work.swap(g_queue);
			}

			for (const request_t& request : work)
			{
				if (g_stop.load())
					break;
				try
				{
					handle(request);
				}
				catch (...)
				{
					MESSAGE_ERROR("[mvfx] sound: request %d threw, skipped", request.m_index);
				}
			}
		}

		for (slot_t& slot : g_slots)
			close_slot(slot);
		g_clips.clear();
		return 0;
	}

	// g_lock held
	void push(request_t request)
	{
		if (g_stop.load())
			return;
		if (!g_thread)
		{
			if (!g_wake)
				g_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
			g_thread = g_wake ? CreateThread(nullptr, 0, worker, nullptr, 0, nullptr) : nullptr;
			if (!g_thread)
				return;
		}
		if (g_queue.size() < 16)
			g_queue.push_back(std::move(request));
		SetEvent(g_wake);
	}
}

void Movement::SyncTrickSoundFiles()
{
	for (int trick = 0; trick < trick_sound_max; trick++)
	{
		const trick_vars_t& vars = trick_vars(trick);
		const std::string& name = GET_VARIABLE(vars.m_file, std::string);
		const float volume = GET_VARIABLE(vars.m_volume, float);
		const bool on = volume > 0.f && (trick != trick_sound_hit || GET_VARIABLE(g_variables.m_hit_sound, bool));
		const int index = on ? GET_VARIABLE(vars.m_sound, int) + vars.m_offset : 0;
		std::lock_guard lock(g_lock);
		const bool renamed = g_custom[trick] != name;
		if (renamed)
			g_custom[trick] = name;
		// picked sound: file loaded + output open before the first play
		if (index != g_warmed[trick] || (renamed && index == 5))
		{
			g_warmed[trick] = index;
			if (index > 0 && index <= k_last_index)
				push({ .m_hit = trick == trick_sound_hit, .m_warm = true, .m_index = index, .m_volume = volume, .m_custom = index == 5 ? name : std::string() });
		}
	}
}

void Movement::PlayTrickSound(int trick)
{
	if (trick < 0 || trick >= trick_sound_max || g_stop.load())
		return;
	const trick_vars_t& vars = trick_vars(trick);
	const int index = GET_VARIABLE(vars.m_sound, int) + vars.m_offset;
	const float volume = GET_VARIABLE(vars.m_volume, float);
	if (index <= 0 || index > k_last_index || volume <= 0.f)
		return;

	std::lock_guard lock(g_lock);
	push({ .m_hit = trick == trick_sound_hit, .m_index = index, .m_volume = volume, .m_custom = index == 5 ? g_custom[trick] : std::string(), .m_asked = GetTickCount64() });
}

void Movement::StopTrickSounds()
{
	HANDLE thread = nullptr;
	{
		std::lock_guard lock(g_lock);
		g_stop.store(true);
		thread = g_thread;
		if (g_wake)
			SetEvent(g_wake);
	}
	if (!thread)
		return;

	if (WaitForSingleObject(thread, 3000) != WAIT_OBJECT_0)
	{
		// the worker is still in winmm: keep this dll mapped so it can return into it
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&worker), &self);
		MESSAGE_ERROR("[mvfx] sound worker did not stop in 3 s: dll pinned (%p): re-inject won't work until the game restarts", static_cast<void*>(self));
		return;
	}

	CloseHandle(thread);
	std::lock_guard lock(g_lock);
	CloseHandle(g_wake);
	g_wake = nullptr;
	g_thread = nullptr;
}
