#pragma once
#include "../utils/utils.h"

#include "../../valve/interfaces/interfaces.h"

#include "../../ext/minhook/minhook.h"

#include "../ui/ui.h"

#include "../cache/cache.h"

#include "directx11/directx11.h"
#include "engine2/engine2.h"
#include "client/mouse_input.h"
#include "input_system/input_system.h"
#include "client/add_entity.h"
#include "client/remove_entity.h"
#include "client/create_move.h"
#include "client/validate_user_command.h"
#include "client/client_hooks.h"
#include "client/check_falling.h"
#include "../features/prediction/air_probe.h"

#include "../features/features.h"

class HooksManager {
public:
	static bool Setup();
	static void Destroy();

	// feature modules may call this from their setup(); MH_Initialize already ran
	template<typename T>
	static bool CreateHook(const std::string& name, const char* moduleName, const char* pattern, bool relative, T** original, void* detour)
	{
		auto patternAddr = Utils::Memory::SignatureScan(moduleName, pattern);
		if (!patternAddr)
		{
			MESSAGE_ERROR("failed to find pattern for: %s", name.c_str());
			return false;
		}

		uint8_t* address = relative ? Utils::Memory::RelativeAddress(patternAddr, 1, 5) : patternAddr;

		if (MH_CreateHook(address, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original)) != MH_OK)
		{
			MESSAGE_ERROR("failed to create hook for: %s", name.c_str());
			return false;
		}

		if (MH_EnableHook(address) != MH_OK)
		{
			MESSAGE_ERROR("failed to enable hook for: %s", name.c_str());
			return false;
		}

		MESSAGE_INFO("successfully hooked: %s", name.c_str());
		return true;
	}
};
