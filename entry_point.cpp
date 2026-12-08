#include "core/menu/menu_deps.h"
#include "core/lua/lua.h"

#include "core/utils/utils.h"
#include "core/schema/schema.h"
#include "core/hooks/hooks.h"
#include "valve/interfaces/interfaces.h"

#include "valve/functions/functions.h"

#include <shellapi.h>

static bool HasInsecureFlag()
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return false;

    bool found = false;
    for (int i = 1; i < argc && !found; i++)
        found = _wcsicmp(argv[i], L"-insecure") == 0;

    LocalFree(argv);
    return found;
}

unsigned long EntryPoint(HMODULE hModule)
{
    // hard gate: never touch the game without -insecure
    //if (!HasInsecureFlag())
    //{
    //    MessageBoxA(nullptr, "botox-cs2: launch CS2 with -insecure", "botox-cs2", MB_OK | MB_ICONERROR);
    //   FreeLibraryAndExitThread(hModule, 0);
    //}a

    Utils::Console::Attach();
    Utils::SDL3::Setup();
    Interfaces::Setup();
    Functions::Setup();

    SchemaManager::Setup();
    HooksManager::Setup();

    while (!g_ctx.m_eject_requested)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

    MESSAGE_INFO("[eject] start");
    g_ctx.m_unloading = true;
    g_lua.shutdown();
    MESSAGE_INFO("[eject] lua shutdown done");
    HooksManager::Destroy();
    std::this_thread::sleep_for(std::chrono::milliseconds(200)); // let in-flight detours return before unmapping
    MESSAGE_INFO("[eject] last line before FreeLibrary ( crash after this = game touching something we left )");
    Utils::Console::Destroy();

    FreeLibraryAndExitThread(hModule, 0);
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hinstDLL);
        if (HANDLE hThread = CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)EntryPoint, hinstDLL, 0, nullptr))
            CloseHandle(hThread);
    }
    return TRUE;
}
