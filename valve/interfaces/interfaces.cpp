#include "interfaces.h"

bool Interfaces::Setup()
{
	pSchemaSystem = (ISchemaSystem*)GetInterface("schemasystem.dll", "SchemaSystem_001");
	pEngineClient = (CEngineClient*)GetInterface("engine2.dll", "Source2EngineToClient001");
	pInputSystem = (CInputSystem*)GetInterface("inputsystem.dll", "InputSystemVersion001");
	pConVar = (IEngineCvar*)GetInterface("tier0.dll", "VEngineCvar007");

	// static object: its ctor stores the CCSGOInput vtable at this global (client 0x1800ee2aa)
	pCSGOInput = (CCSGOInput*)Utils::Memory::RelativeAddress(Utils::Memory::SignatureScan("client.dll", "48 89 05 ? ? ? ? 0F 57 C0 0F 11 05"), 3, 7);
	ppGlobalVars = (CGlobalVars**)Utils::Memory::RelativeAddress(Utils::Memory::SignatureScan("client.dll", "48 8B 0D ? ? ? ? 84 C0 41 8B C6 F3 0F 10 41 30"), 3, 7);
	if (!pCSGOInput || !ppGlobalVars)
		MESSAGE_ERROR("interfaces: csgo input %p, global vars %p", pCSGOInput, ppGlobalVars);
	return true;
}

void* Interfaces::GetInterface(const char* moduleName, const char* interfaceName)
{
	typedef void* (__fastcall* createInterfaceFn)(const char*, int*);

	auto pHandle = GetModuleHandleA(moduleName);
	if (!pHandle)
		return NULL;

	auto createInterface = (createInterfaceFn)GetProcAddress(pHandle, "CreateInterface");
	if (!createInterface)
		return NULL;

	void* pInterface = createInterface(interfaceName, 0);
	if (!pInterface)
		return NULL;

	MESSAGE_INFO("found interface %s" , interfaceName);

	return pInterface;
}
