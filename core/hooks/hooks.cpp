#include "hooks.h"

bool HooksManager::Setup()
{
    if (MH_Initialize() != MH_OK) {
        MESSAGE_ERROR("failed to initialize minhook");
        return false;
    }
    
    Interfaces::pConVar->Setup();

    CreateHook("PresentScene", "gameoverlayRenderer64.dll", "48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 54 41 56 41 57 48 83 EC ? 41 8B F0", false, &PresentScene::oPresentScene, PresentScene::hkPresentScene);
    CreateHook("CreateSwapChain", "gameoverlayRenderer64.dll", "40 53 55 56 57 48 83 EC ? 48 8B F9 49 8B F1 48 8D 0D ? ? ? ? 49 8B D8 48 8B EA E8 ? ? ? ? 48 8D 0D ? ? ? ? E8 ? ? ? ? 48 8D 0D ? ? ? ? E8 ? ? ? ? 48 8D 0D ? ? ? ? E8 ? ? ? ? 48 8B 05 ? ? ? ? 4C 8B CE 4C 8B C3 48 8B D5 48 8B CF FF D0 8B D8 85 C0 78 ? 48 85 F6 74 ? 48 83 3E ? 74 ? 48 8B D5 48 8B CE E8 ? ? ? ? 8B C3 48 83 C4 ? 5F 5E 5D 5B C3 CC CC CC CC CC CC CC CC CC CC CC CC CC CC CC 48 83 EC", false, &CreateSwapChain::oCreateSwapChain, CreateSwapChain::hkCreateSwapChain);
    CreateHook("ResizeBuffers", "gameoverlayRenderer64.dll", "40 53 55 56 57 41 54 41 56 41 57 48 83 EC ? 44 8B E2", false, &ResizeBuffers::oResizeBuffers, ResizeBuffers::hkResizeBuffers);
    CreateHook("OnClientOutput", "engine2.dll", "4C 8B DC 49 89 5B ? 49 89 6B ? 49 89 73 ? 57 41 56 41 57 48 83 EC", false, &OnClientOutput::oOnClientOutput, OnClientOutput::hkOnClientOutput);
    CreateHook("RelativeMouseMode", "inputsystem.dll", "48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 83 EC ? 0F B6 F2", false, &RelativeMouseMode::oSetRelativeMouseMode, RelativeMouseMode::hkSetRelativeMouseMode);
    CreateHook("MouseInput", "client.dll", "40 53 48 83 EC 20 80 B9 BC 0B 00 00 00 48 8B D9 0F 85 81 00 00 00 48 8B 0D", false, &MouseInput::oMouseInput, MouseInput::hkMouseInput);
    CreateHook("AddEntity", "client.dll", "48 89 74 24 ? 57 48 83 EC ? 41 B9 ? ? ? ? 41 8B C0 41 23 C1 48 8B F2 41 83 F8 ? 48 8B F9 44 0F 45 C8 41 81 F9 ? ? ? ? 73 ? FF 81", false, &AddEntity::oAddEntity, AddEntity::hkAddEntity);
    CreateHook("RemoveEntity", "client.dll", "48 89 74 24 ? 57 48 83 EC ? 41 B9 ? ? ? ? 41 8B C0 41 23 C1 48 8B F2 41 83 F8 ? 48 8B F9 44 0F 45 C8 41 81 F9 ? ? ? ? 73 ? FF 89", false, &RemoveEntity::oRemoveEntity, RemoveEntity::hkRemoveEntity);
    CreateHook("CreateMove", "client.dll", "85 D2 0F 85 ? ? ? ? 48 8B C4 44 88 40", false, &CreateMove::oCreateMove, CreateMove::hkCreateMove);
	CreateHook("NetworkGameClientWrapper", "engine2.dll", "40 53 48 83 EC ? 48 8B D9 48 8B 0D ? ? ? ? 48 8B 01 FF 50", false, &NetworkGameClientWrapper::oNetworkGameClientWrapper, NetworkGameClientWrapper::hkNetworkGameClientWrapper);
	CreateHook("ValidateUserCommand", "client.dll", "85 D2 0F 85 ? ? ? ? 48 89 5C 24 ? 56", false, &ValidateUserCommand::oValidateUserCommand, ValidateUserCommand::hkValidateUserCommand);
	CreateHook("FrameStageNotify", "client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 57 48 83 EC ? 48 8B F9 33 ED 48 8B 89 ? ? ? ? 8B DA", false, &FrameStageNotify::oFrameStageNotify, FrameStageNotify::hkFrameStageNotify);
	CreateHook("OverrideView", "client.dll", "40 53 57 48 83 EC ? 48 8B FA E8 ? ? ? ? 48 8B 05 ? ? ? ? 80 78 58 00 0F 84", false, &OverrideView::oOverrideView, OverrideView::hkOverrideView);
	CreateHook("LevelInit", "client.dll", "48 89 74 24 ? 57 48 83 EC ? 48 8B 0D ? ? ? ? 48 8B FA", false, &LevelInit::oLevelInit, LevelInit::hkLevelInit);
	CreateHook("LevelShutdown", "client.dll", "48 83 EC ? 48 8B 0D ? ? ? ? 48 8D 15 ? ? ? ? 45 33 C9 45 33 C0 48 8B 01 FF 50 ? 48 85 C0 74 ? 48 8B 0D ? ? ? ? 48 8B D0 4C 8B 01 41 FF 50 ? 48 83 C4 ? E9", false, &LevelShutdown::oLevelShutdown, LevelShutdown::hkLevelShutdown);
	// the player's air move: many of them in one movement trial (AirProbe); the landing check, silent while a trial runs
	CreateHook("AirMove", "client.dll", "48 8B C4 55 53 56 57 41 56 48 8D 68 C8 48 81 EC 10 01 00 00 0F 29 70 C8 4C 8D 05", false, &AirProbe::oAirMove, AirProbe::hkAirMove);
	CreateHook("CheckFalling", "client.dll", "40 55 57 48 81 EC C8 01 00 00 48 83 79 38 00 48 8B EA 48 8B", false, &CheckFallingHook::oCheckFalling, CheckFallingHook::hkCheckFalling);
	CreateHook("FireEventClientSide", "client.dll", "40 53 56 41 54 48 83 EC 30 48 8B F2 48 8D 99 E0 00 00 00", false, &FireEventClientSide::oFireEventClientSide, FireEventClientSide::hkFireEventClientSide);
	CreateHook("DrawGlow", "client.dll", "40 53 48 83 EC 20 48 8B 54 24 ? 48 8D 59 30 48 8B CB", false, &DrawGlow::oDrawGlow, DrawGlow::hkDrawGlow);
    Features::Setup();
    return true;
}

void HooksManager::Destroy()
{
    Features::Shutdown();
    MESSAGE_INFO("[eject] cache cleanup");
    Cache::Cleanup();
    RenderStackSystem::Clear();

    MESSAGE_INFO("[eject] unhook");
    MH_DisableHook(MH_ALL_HOOKS);
    MH_RemoveHook(MH_ALL_HOOKS);
    MH_Uninitialize();

    MESSAGE_INFO("[eject] renderer destroy");
    Renderer::Destroy();
    MESSAGE_INFO("[eject] hooks destroy done");
}
