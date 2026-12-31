#pragma once
#include <stdint.h>

namespace DWHD {

struct EngineAddrs {
    const char* versionTag;
    uint32_t    peTimestamp;

    // 3D renderer functions
    uintptr_t rdAdvanceFrame;
    uintptr_t rdFinishFrame;
    uintptr_t rdResetCache;
    uintptr_t rdClearZbuf;
    uintptr_t rdCache_Reset;
    uintptr_t rdCache_Flush;
    uintptr_t rdPostFinish;
    uintptr_t stdDisplay_D3DSkip;

    // 3D renderer globals
    uintptr_t rdFrameCount;
    uintptr_t rdCurCamera;
    uintptr_t rdTotalFaces;
    uintptr_t rdNumFaces;
    uintptr_t rdProcFaces;
    uintptr_t rdMaxLight;
    uintptr_t rdMaxGeo;
    uintptr_t rdMaxTex;
    uintptr_t rdRenderOpts;
    uintptr_t vbufBack;
    uintptr_t vbufPrimary;

    // Sith engine gameplay, time & multiplayer
    uintptr_t sithTime_Tick;
    uintptr_t sithMain_Tick;
    uintptr_t sithPlayer_Close;
    uintptr_t sithPhysics_SlopeProj;
    uintptr_t sithTime_deltaMs;
    uintptr_t sithTime_deltaSec;
    uintptr_t sithTime_invDelta;
    uintptr_t sithWorld_pCurWorld;
    uintptr_t sithPlayer_pLocal;

    uintptr_t fnSpawnInSector;
    uintptr_t fnLeaveSector;
    uintptr_t fnEnterSector;
    uintptr_t fnSetPosAndRot;
    uintptr_t fnDestroyThing;
    uintptr_t fnConsolePrint;
    uintptr_t fnPuppetPlayMode;
    uintptr_t fnCogSendMessageEx;
    uintptr_t fnTrackMoveToFrame;

    // Custom droid blueprint sync (real 3D droid appearance for Co-op!)
    uintptr_t dwMain_pHS;
    uintptr_t dwCore_pWorkspaceNodes;
    uintptr_t fnSaveDroidToFile;
    uintptr_t fnLoadDroidFromFile;
    uintptr_t fnDroidStatsBuild;
    uintptr_t fnDroidStatsFree;
    uintptr_t fnListFreeOwned;
    uintptr_t fnRdThingFreeEntry;
    uintptr_t fnRdThingSetModel3;
    uintptr_t fnRdPuppetNew;
    uintptr_t fnRegMatLoader;
    uintptr_t fnRegMatUnloader;
    uintptr_t fnRegModLoader;
    uintptr_t fnRegModUnloader;
    uintptr_t fnRegKeyLoader;
    uintptr_t fnRegKeyUnloader;
    uintptr_t fnCogFreezePlayer;
    uintptr_t fnCogUnfreezePlayer;
    uintptr_t fnInvGet;
    uintptr_t fnInvSet;
    uintptr_t fnInvSetAvail;
    uintptr_t fnWidgetDispatch;

    // In-game audio settings & profile persistence (bidirectional Launcher <-> Options sync)
    uintptr_t dwSettingMusicVol;
    uintptr_t dwSettingSoundVol;
    uintptr_t dwSound_pManager;
    uintptr_t fnUpdateMusicVol;
    uintptr_t fnSetMenuVol;
    uintptr_t fnLoadPlr;
    uintptr_t fnSavePlr;
};

static constexpr EngineAddrs ADDRS_EN_V10 = {
    "EN-1.0 (1998-07)", 0x35ABFA8Eu,
    0x0047EBD0, 0x0047EBF0, 0x0047EC00, 0x0047F560,
    0x004834C0, 0x004835B0, 0x0045C3C0, 0x004FD2B3,
    0x005542C0, 0x005542CC, 0x005B7200, 0x006A2010,
    0x006A2020, 0x006AF870, 0x006AF878, 0x006AF8BC,
    0x006AF8C0, 0x006B5A40, 0x006B17C0,
    0x00449E70, 0x00458780, 0x00467F30, 0x0045C0B4,
    0x00541D3C, 0x00541D40, 0x00541D44,
    0x005426A8, 0x0054CBDC,
    0x00461900, 0x00461330, 0x004613E0, 0x00461730,
    0x00460E20, 0x004580D0,
    0x00455740, 0x00452BE0, 0x0046C7C0,
    0x006B6258, 0x0053D984,
    0x00432580, 0x004328F0,
    0x0040EF00, 0x0040F420,
    0x00402780,
    0x00483060, 0x004830D0, 0x004820C0,
    0x00481B00, 0x00481B10, 0x0047FE40, 0x0047FE50, 0x0047D850, 0x0047D860,
    0x0044C270, 0x0044C2E0,
    0x00451E50, 0x00451E90, 0x00451FE0, 0x00444D00,
    0x00527D5C, 0x00527D60, 0x0053D960,
    0x0045EA00, 0x00445760, 0x00429200, 0x004296D0
};

static constexpr EngineAddrs ADDRS_FR_V101 = {
    "FR-1.01 (1999-04)", 0x370D31E4u,
    0x0047E9A0, 0x0047E9C0, 0x0047E9D0, 0x0047F330,
    0x00483280, 0x00483370, 0x00456B90, 0x004FD073,
    0x00554360, 0x0055436C, 0x005B72A0, 0x006A20B0,
    0x006A20C0, 0x006AF910, 0x006AF918, 0x006AF95C,
    0x006AF960, 0x006B5AE0, 0x006B1860,
    0x00449C60, 0x00458560, 0x00467D00, 0x0045BE94,
    0x00541DDC, 0x00541DE0, 0x00541DE4,
    0x00542748, 0x0054CC7C,
    0x004616D0, 0x00461100, 0x004611B0, 0x00461500,
    0x00460BF0, 0x00457EB0,
    0x00455530, 0x004529D0, 0x0046C590,
    0x006B62F8, 0x0053DA24,
    0x00432350, 0x004326C0,
    0x0040EEF0, 0x0040F410,
    0x00402780,
    0x00482E30, 0x00482EA0, 0x00481E90,
    0x004818D0, 0x004818E0, 0x0047FC10, 0x0047FC20, 0x0047D620, 0x0047D630,
    0x0044C060, 0x0044C0D0,
    0x00451C40, 0x00451C80, 0x00451DD0, 0x00444AE0,
    0x00527D5C, 0x00527D60, 0x0053DA00,
    0x0045E7D0, 0x00445540, 0x00428F70, 0x00429440
};

extern EngineAddrs g_addr;
extern bool        g_isFrenchExe;

} // namespace DWHD
