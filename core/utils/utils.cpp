#include "utils.h"
#include "perf.h"
#include <share.h>
#include <cstring>
#include <atomic>
#include <DbgHelp.h>
#pragma comment( lib, "dbghelp.lib" )

namespace
{
	LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter = nullptr;

	/* crash nobody caught: stack dump next to the log, then whoever was there before ( WER ). no log mutex: the crashed thread may hold it */
	LONG WINAPI write_crash_dump( EXCEPTION_POINTERS* info )
	{
		static std::atomic< bool > s_done{ false };
		if ( !s_done.exchange( true ) ) {
			const HANDLE out = CreateFileA( "C:\\botox-cs2\\botox_crash.dmp", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
			if ( out != INVALID_HANDLE_VALUE ) {
				MINIDUMP_EXCEPTION_INFORMATION exception{ GetCurrentThreadId( ), info, FALSE };
				MiniDumpWriteDump( GetCurrentProcess( ), GetCurrentProcessId( ), out,
				                   static_cast< MINIDUMP_TYPE >( MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithUnloadedModules | MiniDumpWithThreadInfo ),
				                   &exception, nullptr, nullptr );
				CloseHandle( out );
			}
		}
		return g_prev_filter ? g_prev_filter( info ) : EXCEPTION_CONTINUE_SEARCH;
	}

	/* tier0 ILoggingListener ( RE'd 12-06, tier0 dispatcher 0x180127ea0 ): vt[0] Log( ctx, msg ), vt[1] Flush, vt[4] channel flags
	   changed, 2/3 unseen. called on any thread under tier0's log lock: only touch our file mutex here */
	struct game_log_listener_t {
		virtual void log( const void*, const char* msg )
		{
			if ( !msg || ( !std::strstr( msg, "[f_" ) && !std::strstr( msg, "[mvfx]" ) ) )
				return;
			char line[ 1024 ]{ };
			strncpy_s( line, msg, _TRUNCATE );
			for ( std::size_t n = std::strlen( line ); n && ( line[ n - 1 ] == '\n' || line[ n - 1 ] == '\r' ); --n )
				line[ n - 1 ] = 0;
			MESSAGE_INFO( "[js] %s", line );
		}
		virtual int flush( ) { return 0; }
		virtual int unk2( ) { return 0; }
		virtual int unk3( ) { return 0; }
		virtual int channel_flags( int ) { return 0; }
		virtual int unk5( ) { return 0; }
		virtual int unk6( ) { return 0; }
		virtual int unk7( ) { return 0; }
	} g_game_log{ };

	using listener_fn = void( __cdecl* )( void* );
	bool g_game_log_on = false;

	listener_fn tier0_fn( const char* name )
	{
		const HMODULE tier0 = GetModuleHandleA( "tier0.dll" );
		return tier0 ? reinterpret_cast< listener_fn >( GetProcAddress( tier0, name ) ) : nullptr;
	}
}

void Utils::Console::Attach()
{
	CreateDirectoryA("C:\\botox-cs2", nullptr);
	// the last session's log survives a relaunch
	MoveFileExA("C:\\botox-cs2\\botox_debug.log", "C:\\botox-cs2\\botox_debug_prev.log", MOVEFILE_REPLACE_EXISTING);
	// shared read: log readable while game runs (fopen_s = exclusive)
	log = _fsopen("C:\\botox-cs2\\botox_debug.log", "w", _SH_DENYWR);
#ifdef _DEBUG
    AllocConsole();
    freopen_s(&file, "CONOUT$", "w", stdout);
    SetConsoleTitleA("command line");
#endif
	g_prev_filter = SetUnhandledExceptionFilter(write_crash_dump);
	MESSAGE_SUCCESS("console attached");
	/* game console lines from our panorama js ( $.Msg '[f_*]' ) -> this log */
	if ( const listener_fn reg = tier0_fn( "LoggingSystem_RegisterLoggingListener" ) ) {
		reg( &g_game_log );
		g_game_log_on = true;
	}
	MESSAGE_INFO( "game console bridge %s", g_game_log_on ? "on ( js lines tagged [js] )" : "OFF ( tier0 export missing )" );
}
void Utils::Console::Destroy()
{
	SetUnhandledExceptionFilter(g_prev_filter);
	/* before our mutex: unregister waits on tier0's log lock, an in-flight log() under it waits on our mutex */
	if ( g_game_log_on ) {
		if ( const listener_fn unreg = tier0_fn( "LoggingSystem_UnregisterLoggingListener" ) )
			unreg( &g_game_log );
		g_game_log_on = false;
	}
	std::lock_guard lock(mutex);
    if (file)
    {
        fclose(file);
        file = nullptr;
		FreeConsole();
    }
	if (log)
	{
		fclose(log);
		log = nullptr;
	}
}

void Utils::Console::LogToConsole(ConsoleColor color, const char* prefix, const char* file, int line, const char* format, ...)
{
	char buffer[1024];

	va_list args;
	va_start(args, format);
	vsnprintf_s(buffer, sizeof(buffer), _TRUNCATE, format, args);
	va_end(args);

	const char* filename = strrchr(file, '\\');
	if (!filename) filename = strrchr(file, '/');
	filename = filename ? filename + 1 : file;

	PERF_SCOPE("log line write ( lock + fflush )");
	std::lock_guard lock(mutex);
	if (log)
	{
		SYSTEMTIME t;
		GetLocalTime(&t);
		fprintf(log, "%02d:%02d:%02d.%03d %s%s (%s:%d)\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, prefix, buffer, filename, line);
		fflush(log);
	}

	if (!Console::file)
		return;

	HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
	SetConsoleTextAttribute(hConsole, (WORD)color);
	std::cout << prefix;
	SetConsoleTextAttribute(hConsole, (WORD)ConsoleColor::Default);
	std::cout << buffer;
	SetConsoleTextAttribute(hConsole, (WORD)ConsoleColor::FileLine);
	std::cout << " (" << filename << ":" << line << ")";
	SetConsoleTextAttribute(hConsole, (WORD)ConsoleColor::Default);
	std::cout << std::endl;
}

void* Utils::Memory::GetVMT(void* classBase, std::size_t index)
{
	void** vtable = *reinterpret_cast<void***>(classBase);
	return vtable[index];
}

uint8_t* Utils::Memory::SignatureScan(const char* moduleName, const char* pattern)
{
	HMODULE module_handle = GetModuleHandle(moduleName);

	if (!module_handle)
	{
		return nullptr;
	}

	PIMAGE_DOS_HEADER dos_header = reinterpret_cast<PIMAGE_DOS_HEADER>(module_handle);
	PIMAGE_NT_HEADERS nt_headers = reinterpret_cast<PIMAGE_NT_HEADERS>(reinterpret_cast<std::uint8_t*>(module_handle) + dos_header->e_lfanew);

	std::size_t size_of_image = nt_headers->OptionalHeader.SizeOfImage;
	std::vector<std::uint32_t> pattern_bytes = Utils::Memory::SignatureToByte(pattern);
	std::uint8_t* image_base = reinterpret_cast<std::uint8_t*>(module_handle);

	std::size_t pattern_size = pattern_bytes.size();
	std::uint32_t* array_of_bytes = pattern_bytes.data();

	for (std::size_t i = 0; i < size_of_image - pattern_size; i++)
	{
		bool found = true;

		for (std::size_t j = 0; j < pattern_size; j++)
		{
			if (image_base[i + j] != array_of_bytes[j] && array_of_bytes[j] != -1)
			{
				found = false;
				break;
			}
		}

		if (found)
		{
			return &image_base[i];
		}
	}

	return nullptr;
}

uint8_t* Utils::Memory::RelativeAddress(uint8_t* address, std::ptrdiff_t offset, std::ptrdiff_t instructionSize)
{
	if (!address)
		return nullptr;

	int32_t rel = *reinterpret_cast<int32_t*>(address + offset);

	uintptr_t rip = reinterpret_cast<uintptr_t>(address) + instructionSize;

	return reinterpret_cast<uint8_t*>(rip + rel);
}

std::vector<std::uint32_t>  Utils::Memory::SignatureToByte(const char* pattern)
{
	std::vector<std::uint32_t> bytes;
	char* start = const_cast<char*>(pattern);
	char* end = const_cast<char*>(pattern) + std::strlen(pattern);

	for (char* current = start; current < end; current++)
	{
		if (*current == '?')
		{
			current++;

			if (*current == '?')
			{
				current++;
			}

			bytes.push_back(-1);
		}
		else
		{
			bytes.push_back(std::strtoul(current, &current, 16));
		}
	}

	return bytes;
}

bool Utils::SDL3::Setup()
{
	auto hSDL3 = GetModuleHandleA(("SDL3.dll"));
	if (!hSDL3) {
		MESSAGE_ERROR("failed to find sdl3.dll");
		return false;
	}

	warpMouseInWindow = (fnWarpMouseInWindow)GetProcAddress(hSDL3, ("SDL_WarpMouseInWindow"));

	if (!warpMouseInWindow)
	{
		MESSAGE_ERROR("failed to find SDL_WarpMouseInWindow");
		return false;
	}


	MESSAGE_SUCCESS("successfully setup sdl3");

	return true;
}
