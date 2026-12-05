#pragma once
#include "../../core/utils/utils.h"

#include "schema_system.h"
#include "engine_client.h"
#include "input_system.h"

#include "../convars/convars.h"

class CCSGOInput;

// CGlobalVarsBase: +0x44 tick (CreateMove compares it with base->ClientTick), +0x30 curtime (cross-ref solace)
class CGlobalVars {
public:
	PAD(0x30);
	float CurTime;
	PAD(0x10);
	int TickCount;
};
static_assert(offsetof(CGlobalVars, CurTime) == 0x30 && offsetof(CGlobalVars, TickCount) == 0x44);

class Interfaces {
public:
	static inline ISchemaSystem* pSchemaSystem = nullptr;
	static inline CInputSystem* pInputSystem = nullptr;
	static inline CEngineClient* pEngineClient = nullptr;
	static inline IEngineCvar* pConVar = nullptr;
	static inline CCSGOInput* pCSGOInput = nullptr;
	static inline CGlobalVars** ppGlobalVars = nullptr; // swapped per map, read through GlobalVars()
	static CGlobalVars* GlobalVars() { return ppGlobalVars ? *ppGlobalVars : nullptr; }
	static bool Setup();
private:
	static void* GetInterface(const char* moduleName, const char* interfaceName);
};