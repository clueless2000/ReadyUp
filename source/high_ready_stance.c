/*
 * high_ready_stance.c
 *
 * Door Kickers 2 native mod (dk2ml API v3) — "Ready Up":
 *   - Replaces friendly units' Low Ready stance with tactical High Ready or
 *     High Port for primaries (rifles, shotguns, SMGs, PDWs — including PDWs
 *     equipped in secondary slots) and compressed High Ready for pistols,
 *     preserving smooth native ready-to-shoot transitions.
 *   - Adds COD 3rd-person style one-handed Tactical Sprint for primaries and
 *     pistols (global + per-unit + Modloader Options + Co-op sync).
 *   - Supports Keep Ready Until Contact, automatic wall-barrel folding,
 *     compact in-mission ImGui panel, and full bidirectional Co-op sync.
 *
 * Zero stock XML overrides; zero hardcoded addresses/offsets/sizes; zero
 * raw cached entity pointer dereferences (strictly entity-ID pool lookups).
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dk2ml/dk2ml.h"

#define MOD_NAME "Ready Up"
#define MOD_VERSION "1.1"
#define MOD_AUTHOR "Local"
#define MOD_GAME_VERSION 116u

#define ENTITY_POOL_CAP 12000u
#define READY_DELAY_MIN_SEC 0.0f
#define READY_DELAY_MAX_SEC 10.0f
#define READY_DELAY_DEF_SEC 1.5f
#define AIM_HOLD_MIN_SEC 0.0f
#define AIM_HOLD_MAX_SEC 3.0f
#define AIM_HOLD_DEF_SEC 0.6f
#define TRANSITION_BASE_MS 333.0f
#define ANIM_SPEED_MIN 0.50f
#define ANIM_SPEED_MAX 2.50f
#define WALL_FOLD_MIN_DIST 0.40f
#define WALL_FOLD_MAX_DIST 1.50f
#define WALL_FOLD_DEF_DIST 0.88f
#define TEAMMATE_RANGE_MIN 1.5f
#define TEAMMATE_RANGE_MAX 12.0f
#define TEAMMATE_RANGE_DEF 6.5f
#define TEAMMATE_FLAG_MIN_FWD    0.25f
#define TEAMMATE_FLAG_ENTER_LAT  0.58f
#define TEAMMATE_FLAG_EXIT_LAT   0.68f
#define TEAMMATE_FLAG_HOLD_MS    250
#define IND_SCALE_MIN 0.75f
#define IND_SCALE_MAX 1.50f
#define IND_SCALE_DEF 1.00f
#define RAYCAST_BUF_MAX 256
#define COOP_OUT_CAP 32
#define COOP_MSG_LEN 64
#define REPLAY_MAGIC 0x32505552u /* 'RUP2' */
#define REPLAY_VERSION 2u
#define REPLAY_MAX_EVENTS 65536

enum {
    EQP_OVR_NONE = 0,
    EQP_OVR_GUARDED = 1,
    EQP_OVR_READIED_TO_GUARDED = 2,
    EQP_OVR_GUARDED_TO_READIED = 3
};

DK2ML_PLUGIN_MANIFEST(DK2ML_API_VERSION, MOD_NAME, MOD_VERSION, MOD_AUTHOR, "", MOD_GAME_VERSION);

/* Compressed/Guarded stance enum values (0/1/2 preserved for INI/Co-op/Replay compatibility) */
enum {
    STANCE_INHERIT    = -1,
    STANCE_LOW_PORT   =  0, /* Native DK2 idle_low (-64 deg across chest = Low Port) */
    STANCE_HIGH_READY =  1,
    STANCE_HIGH_PORT  =  2,
    STANCE_LOW_READY  =  3  /* True compressed Low Ready (-38 deg straight ahead) */
};

enum {
    PISTOL_LOW_PORT   = 0,  /* Native DK2 pistol idle_low (-53 deg across body = Low Port) */
    PISTOL_HIGH_READY = 1,
    PISTOL_LOW_READY  = 2   /* True compressed Pistol Low Ready (-34 deg straight ahead) */
};

enum {
    MELEE_STYLE_VANILLA       = 0,
    MELEE_STYLE_MUZZLE_STRIKE = 1
};

enum {
    CANT_INHERIT = -1,
    CANT_OFF     =  0,
    CANT_AUTO    =  1, /* Auto-cant under NVGs / darkness */
    CANT_ON      =  2  /* Always cant while aiming / firing */
};

/* Custom animation clip slots cached from g_actualAnimationLibrary */
enum {
    CLIP_RIFLE_IDLE_HR = 0,
    CLIP_RIFLE_WALK_HR,
    CLIP_RIFLE_LOWER_HR,
    CLIP_RIFLE_RAISE_HR,
    CLIP_RIFLE_IDLE_HP,
    CLIP_RIFLE_WALK_HP,
    CLIP_RIFLE_LOWER_HP,
    CLIP_RIFLE_RAISE_HP,
    CLIP_RIFLE_IDLE_LRC,
    CLIP_RIFLE_WALK_LRC,
    CLIP_RIFLE_LOWER_LRC,
    CLIP_RIFLE_RAISE_LRC,
    CLIP_PISTOL_IDLE_HR,
    CLIP_PISTOL_WALK_HR,
    CLIP_PISTOL_LOWER_HR,
    CLIP_PISTOL_RAISE_HR,
    CLIP_PISTOL_IDLE_LRC,
    CLIP_PISTOL_WALK_LRC,
    CLIP_PISTOL_LOWER_LRC,
    CLIP_PISTOL_RAISE_LRC,
    CLIP_RIFLE_TAC_SPRINT,
    CLIP_PISTOL_TAC_SPRINT,
    /* Layer 2: Canted Compressed Low Ready & Simultaneous Ready <-> Canted Aim transitions (speed-scaled) */
    CLIP_RIFLE_CANT_IDLE_LRC,
    CLIP_RIFLE_CANT_WALK_LRC,
    CLIP_RIFLE_CANT_LOWER_HR,
    CLIP_RIFLE_CANT_RAISE_HR,
    CLIP_RIFLE_CANT_LOWER_HP,
    CLIP_RIFLE_CANT_RAISE_HP,
    CLIP_RIFLE_CANT_LOWER_LRC,
    CLIP_RIFLE_CANT_RAISE_LRC,
    CLIP_RIFLE_CANT_LOWER_LP,
    CLIP_RIFLE_CANT_RAISE_LP,
    /* Direct Ready <-> Canted True Low Ready (-20 deg) transitions (no 0 deg overshoot) */
    CLIP_RIFLE_CANT_LR_LOWER_HR,
    CLIP_RIFLE_CANT_LR_RAISE_HR,
    CLIP_RIFLE_CANT_LR_LOWER_HP,
    CLIP_RIFLE_CANT_LR_RAISE_HP,
    CLIP_RIFLE_CANT_LR_LOWER_LRC,
    CLIP_RIFLE_CANT_LR_RAISE_LRC,
    CLIP_RIFLE_CANT_LR_LOWER_LP,
    CLIP_RIFLE_CANT_LR_RAISE_LP,
    /* Direct Ready <-> Flat True Low Ready (-22 deg) transitions (no 0 deg ADS overshoot) */
    CLIP_RIFLE_LR_LOWER_HR,
    CLIP_RIFLE_LR_RAISE_HR,
    CLIP_RIFLE_LR_LOWER_HP,
    CLIP_RIFLE_LR_RAISE_HP,
    CLIP_RIFLE_LR_LOWER_LRC,
    CLIP_RIFLE_LR_RAISE_LRC,
    CLIP_RIFLE_LR_LOWER_LP,
    CLIP_RIFLE_LR_RAISE_LP,
    CLIP_PISTOL_LR_LOWER_HR,
    CLIP_PISTOL_LR_RAISE_HR,
    CLIP_PISTOL_LR_LOWER_LRC,
    CLIP_PISTOL_LR_RAISE_LRC,
    CLIP_PISTOL_LR_LOWER_LP,
    CLIP_PISTOL_LR_RAISE_LP,
    CLIP_SPEED_SCALED_COUNT,
    /* Layer 1: True Low Ready (native 1.0x speedSyncWithUnit, never scaled by g_optAnimSpeed) */
    CLIP_RIFLE_LR_IDLE = CLIP_SPEED_SCALED_COUNT,
    CLIP_RIFLE_LR_WALK_F,
    CLIP_RIFLE_LR_WALK_B,
    CLIP_RIFLE_LR_WALK_L,
    CLIP_RIFLE_LR_WALK_R,
    CLIP_PISTOL_LR_IDLE,
    CLIP_PISTOL_LR_WALK_F,
    CLIP_PISTOL_LR_WALK_B,
    CLIP_PISTOL_LR_WALK_L,
    CLIP_PISTOL_LR_WALK_R,
    /* Standing Tactical Weapon Cant (~45 deg inward roll, native 1.0x speedSyncWithUnit & fire) */
    CLIP_RIFLE_CANT_IDLE,
    CLIP_RIFLE_CANT_WALK_F,
    CLIP_RIFLE_CANT_WALK_B,
    CLIP_RIFLE_CANT_WALK_L,
    CLIP_RIFLE_CANT_WALK_R,
    CLIP_RIFLE_CANT_FIRE,
    /* Combined Canted True Low Ready (-20 deg depressed muzzle + -45 deg inward roll, native 1.0x) */
    CLIP_RIFLE_CANT_LR_IDLE,
    CLIP_RIFLE_CANT_LR_WALK_F,
    CLIP_RIFLE_CANT_LR_WALK_B,
    CLIP_RIFLE_CANT_LR_WALK_L,
    CLIP_RIFLE_CANT_LR_WALK_R,
    /* Muzzle Strike variations (1.0x so Event frame="7" stays synced to meleeActionTimeMsec) */
    CLIP_RIFLE_MELEE_LP,
    CLIP_RIFLE_MELEE_HR,
    CLIP_RIFLE_MELEE_HP,
    CLIP_RIFLE_MELEE_LRC,
    CLIP_RIFLE_MELEE_DEP_LR,
    CLIP_RIFLE_MELEE_AIM,
    CLIP_RIFLE_MELEE_CANT_LP,
    CLIP_RIFLE_MELEE_CANT_HR,
    CLIP_RIFLE_MELEE_CANT_HP,
    CLIP_RIFLE_MELEE_CANT_LRC,
    CLIP_RIFLE_MELEE_CANT_LR,
    CLIP_RIFLE_MELEE_CANT_AIM,
    CLIP_PISTOL_MELEE_LP,
    CLIP_PISTOL_MELEE_HR,
    CLIP_PISTOL_MELEE_LRC,
    CLIP_PISTOL_MELEE_DEP_LR,
    CLIP_PISTOL_MELEE_AIM,
    CLIP_COUNT
};

static const char* const kClipNames[CLIP_COUNT] = {
    "hr_rifle_idle_hr",
    "hr_rifle_walk_hr",
    "hr_rifle_lower_hr",
    "hr_rifle_raise_hr",
    "hr_rifle_idle_hp",
    "hr_rifle_walk_hp",
    "hr_rifle_lower_hp",
    "hr_rifle_raise_hp",
    "hr_rifle_idle_lrc",
    "hr_rifle_walk_lrc",
    "hr_rifle_lower_lrc",
    "hr_rifle_raise_lrc",
    "hr_pistol_idle_hr",
    "hr_pistol_walk_hr",
    "hr_pistol_lower_hr",
    "hr_pistol_raise_hr",
    "hr_pistol_idle_lrc",
    "hr_pistol_walk_lrc",
    "hr_pistol_lower_lrc",
    "hr_pistol_raise_lrc",
    "hr_rifle_tac_sprint",
    "hr_pistol_tac_sprint",
    "hr_rifle_cant_idle_lrc",
    "hr_rifle_cant_walk_lrc",
    "hr_rifle_cant_lower_hr",
    "hr_rifle_cant_raise_hr",
    "hr_rifle_cant_lower_hp",
    "hr_rifle_cant_raise_hp",
    "hr_rifle_cant_lower_lrc",
    "hr_rifle_cant_raise_lrc",
    "hr_rifle_cant_lower_lp",
    "hr_rifle_cant_raise_lp",
    "hr_rifle_cant_lr_lower_hr",
    "hr_rifle_cant_lr_raise_hr",
    "hr_rifle_cant_lr_lower_hp",
    "hr_rifle_cant_lr_raise_hp",
    "hr_rifle_cant_lr_lower_lrc",
    "hr_rifle_cant_lr_raise_lrc",
    "hr_rifle_cant_lr_lower_lp",
    "hr_rifle_cant_lr_raise_lp",
    "hr_rifle_lr_lower_hr",
    "hr_rifle_lr_raise_hr",
    "hr_rifle_lr_lower_hp",
    "hr_rifle_lr_raise_hp",
    "hr_rifle_lr_lower_lrc",
    "hr_rifle_lr_raise_lrc",
    "hr_rifle_lr_lower_lp",
    "hr_rifle_lr_raise_lp",
    "hr_pistol_lr_lower_hr",
    "hr_pistol_lr_raise_hr",
    "hr_pistol_lr_lower_lrc",
    "hr_pistol_lr_raise_lrc",
    "hr_pistol_lr_lower_lp",
    "hr_pistol_lr_raise_lp",
    "hr_rifle_lr_idle",
    "hr_rifle_lr_walk_f",
    "hr_rifle_lr_walk_b",
    "hr_rifle_lr_walk_l",
    "hr_rifle_lr_walk_r",
    "hr_pistol_lr_idle",
    "hr_pistol_lr_walk_f",
    "hr_pistol_lr_walk_b",
    "hr_pistol_lr_walk_l",
    "hr_pistol_lr_walk_r",
    "hr_rifle_cant_idle",
    "hr_rifle_cant_walk_f",
    "hr_rifle_cant_walk_b",
    "hr_rifle_cant_walk_l",
    "hr_rifle_cant_walk_r",
    "hr_rifle_cant_fire",
    "hr_rifle_cant_lr_idle",
    "hr_rifle_cant_lr_walk_f",
    "hr_rifle_cant_lr_walk_b",
    "hr_rifle_cant_lr_walk_l",
    "hr_rifle_cant_lr_walk_r",
    "hr_rifle_melee_lr",
    "hr_rifle_melee_hr",
    "hr_rifle_melee_hp",
    "hr_rifle_melee_lrc",
    "hr_rifle_melee_dep_lr",
    "hr_rifle_melee_aim",
    "hr_rifle_melee_cant_lp",
    "hr_rifle_melee_cant_hr",
    "hr_rifle_melee_cant_hp",
    "hr_rifle_melee_cant_lrc",
    "hr_rifle_melee_cant_lr",
    "hr_rifle_melee_cant_aim",
    "hr_pistol_melee_lr",
    "hr_pistol_melee_hr",
    "hr_pistol_melee_lrc",
    "hr_pistol_melee_dep_lr",
    "hr_pistol_melee_aim"
};

static const char* const kCantModeLabels[] = {
    "Off",
    "Auto (NVG/Dark)",
    "Always On"
};

static const char* const kCantPriorityLabels[] = {
    "Canted Low Ready (Non-Aiming)",
    "Full Canted Aim (Override Low Ready)"
};

static const char* const kCantAutoTriggerLabels[] = {
    "NVG + Night or NVG View",
    "NVG View Only",
    "Night (NVG View Off)",
    "Anytime NVG Equipped",
    "Off"
};

static const char* const kDepressedTargetLabels[] = {
    "Rifles & Pistols",
    "Rifles Only",
    "Pistols Only"
};

static const char* const kTeammateStanceLabels[] = {
    "High Ready",
    "High Port",
    "Unit's Compressed Stance"
};

static const char* const kPrimaryStanceLabels[] = {
    "Low Port (Native)",
    "High Ready",
    "High Port",
    "Low Ready (Compressed)"
};

static const char* const kPistolStanceLabels[] = {
    "Low Port (Native)",
    "High Ready",
    "Low Ready (Compressed)"
};

static const char* const kMeleeStyleLabels[] = {
    "Vanilla",
    "Muzzle Strike"
};

/* Function pointer types */
typedef void* (*FnGetType)(const void* entity);
typedef void* (*FnSetPrimaryAnimation)(void* humanClient, const char* animName, int32_t duration, float startTime, bool force);
typedef void* (*FnGetSelectedHuman)(void* gameInput);
typedef bool  (*FnRaycastClosestHit)(const void* colWorld, const void* params, void* result);
typedef void  (*FnNetSendChatMessage)(void* gameClient, const char* msg);
typedef bool  (*FnCanLocalClientControl)(const void* humanClient);
typedef int   (*FnBaseConcealment)(const void* humanClient);
typedef int   (*FnCurrentConcealment)(const void* humanServer);
typedef int32_t (*FnGetSkelNodeForRo)(uint32_t roIndex, const void* skeleton);
typedef void  (*FnAddAttachmentToSkel)(uint32_t roIndex, void* skeleton);
typedef void  (*FnChangeParentForNode)(void* skeleton, int32_t nodeId, int32_t newParentId);
typedef void  (*FnMat34Mul)(const void* a, const void* b, void* out);

typedef struct { float x, y; } ImVec2;
typedef struct { float x, y, z; } Vec3;
typedef struct { float x, y, z, w; } ImVec4;

typedef bool (*FnIsAnyMenuOpened)(void* gameGui);
typedef bool (*FnImGuiBegin)(const char* name, bool* p_open, int flags);
typedef void (*FnImGuiEnd)(void);
typedef void (*FnImGuiText)(const char* fmt, ...);
typedef void (*FnImGuiTextColored)(const ImVec4* col, const char* fmt, ...);
typedef bool (*FnImGuiButton)(const char* label, const ImVec2* size);
typedef void (*FnImGuiSameLine)(float offset_from_start_x, float spacing);
typedef void (*FnImGuiSeparator)(void);
typedef bool (*FnImGuiCheckbox)(const char* label, bool* v);
typedef bool (*FnImGuiSliderScalar)(const char* label, int dataType, void* pData, const void* pMin, const void* pMax, const char* format, int flags);
typedef void (*FnImGuiPushStyleColorU32)(int idx, uint32_t col);
typedef void (*FnImGuiPopStyleColor)(int count);
typedef void (*FnImGuiPushStyleVarFloat)(int idx, float val);
typedef void (*FnImGuiPopStyleVar)(int count);
typedef void (*FnDrawPushClipRect)(void* dl, ImVec2 clipMin, ImVec2 clipMax, bool intersect);
typedef void (*FnDrawPopClipRect)(void* dl);
typedef void (*FnDrawAddConvexPolyFilled)(void* dl, const ImVec2* points, int numPoints, uint32_t col);
typedef void (*FnDrawAddPolyline)(void* dl, const ImVec2* points, int numPoints, uint32_t col, int flags, float thickness);

#define RU_COL32(r,g,b,a) (((uint32_t)(a)<<24)|((uint32_t)(b)<<16)|((uint32_t)(g)<<8)|((uint32_t)(r)))

typedef struct DWC_IndicatorState_V1 {
    uint32_t structSize;
    bool (*IsBadgeActiveForHuman)(const void* humanClient);
} DWC_IndicatorState_V1;

/* Loader API & persisted settings */
static const DK2ML_API* g_api = NULL;
static wchar_t g_iniPath[1024] = {0};

static bool  g_optMasterEnabled = true;
static bool  g_optDepressedLowReady = true; /* Layer 1: shoulder-mounted True Low Ready when readied & not aiming at target */
static int   g_optDepressedTarget = 0;      /* 0=Rifles & Pistols, 1=Rifles Only, 2=Pistols Only */
static bool  g_optLookAtRaisesAim = false;  /* false=Look-At/Pie stays True Low Ready; true=raises immediately to ADS/Cant */
static float g_optAimHoldSec = AIM_HOLD_DEF_SEC; /* Post-target/post-fire hold before dropping back to True Low Ready */
static bool  g_optTeammateHighReady = true; /* Auto High Ready when flagging a standing teammate (FFP/RGO compatible) */
static float g_optTeammateRange = TEAMMATE_RANGE_DEF; /* Forward detection range (m) */
static int   g_optTeammateStance = 0;       /* 0=High Ready, 1=High Port, 2=Unit's Compressed Stance */
static bool  g_optIgnoreCrouchedTm = true;  /* Skip crouched teammates so standing troopers can aim over them */
static bool  g_optWallAutoFold = true;      /* Automatic wall-barrel folding */
static float g_optWallFoldDist = WALL_FOLD_DEF_DIST; /* Wall-barrel raycast distance (m) */
static int   g_optGlobalPrimary = STANCE_HIGH_READY;
static int   g_optGlobalPistol  = PISTOL_HIGH_READY;
static bool  g_optTacSprintGlob = true;
static float g_optAnimSpeed     = 1.25f;
static float g_optReadyDelaySec = READY_DELAY_DEF_SEC; /* Auto Ready-Up return delay after contact/order ends */
static int   g_optCycleVk        = 'J';
static int   g_optCycleMod       = 0; /* 0..7 matching kModifierLabels */
static int   g_optGlobalCycleVk  = 'J'; /* Cycles the Global Primary/PDW stance for all non-overridden units */
static int   g_optGlobalCycleMod = 2;   /* Shift */
static int   g_optPanelVk        = 'K';
static int   g_optPanelMod       = 0;
static int   g_optKeepReadyVk    = 'L';
static int   g_optKeepReadyMod   = 0;
static int   g_optKeepReadyAllVk = 0; /* Unbound by default; toggles Keep Ready on ALL units */
static int   g_optKeepReadyAllMod = 0;
static int   g_optCantVk         = 'C'; /* Toggles Canted Aim ON/OFF on selected unit (or global if none) */
static int   g_optCantMod        = 0;
static int   g_optCantAllVk      = 'C'; /* Toggles Canted Aim ON/OFF for ALL units at once (default Shift+C) */
static int   g_optCantAllMod     = 2;   /* Shift */
static int   g_optGlobalCantMode = CANT_AUTO; /* 0=Off, 1=Auto, 2=Always On */
static int   g_optCantPriority   = 0;   /* 0=Canted Low Ready, 1=Full Canted Aim (Override Low Ready) */
static int   g_optCantAutoTrigger = 0;  /* 0=NVG+Night/NVGView, 1=NVGViewOnly, 2=Night(NVGViewOff), 3=AnytimeNVG, 4=Off */
static bool  g_optShowCantIndicator = true;
static float g_optIndicatorScale = IND_SCALE_DEF; /* HUD diamond scale multiplier */
static bool  g_optKeepReadyGlob  = false;

static const char* const kModifierLabels[8] = {
    "None",
    "Ctrl",
    "Shift",
    "Alt",
    "Ctrl+Shift",
    "Ctrl+Alt",
    "Shift+Alt",
    "Ctrl+Shift+Alt"
};
#define MODIFIER_CHOICE_COUNT 8
static bool  g_optShowKeepReadyIndicator = true;
static int   g_optMeleeStyle    = MELEE_STYLE_MUZZLE_STRIKE;
static bool  g_optShowPanel     = false;

/* Mission state */
static bool    g_inMission = false;
static int64_t g_gameStateRunning = 0;
static bool    g_inRefresh = false;

/* Resolved game symbols & offsets */
static void* g_fnSetPrimaryAnim = NULL;
static void* g_fnSetSecondaryAnim = NULL;
static void* g_fnPlayAnimation = NULL;
static void* g_fnGetAnimation = NULL;
static void* g_fnOnNewStateReceived = NULL;
static void* g_fnNetProcessCommand = NULL;
static void* g_fnSetInventory = NULL;
static void* g_fnUpdateTransforms = NULL;
static FnSetPrimaryAnimation g_callSetPrimaryAnim = NULL;
static FnNetSendChatMessage g_fnNetSendChatMessage = NULL;
static FnCanLocalClientControl g_fnCanLocalClientControl = NULL;
static FnBaseConcealment g_fnBaseConcealment = NULL;
static FnCurrentConcealment g_fnCurrentConcealment = NULL;
static FnGetSkelNodeForRo g_callGetSkelNodeForRo = NULL;
static FnAddAttachmentToSkel g_callAddAttachmentToSkeleton = NULL;
static FnChangeParentForNode g_callChangeParentForNode = NULL;
static FnMat34Mul g_callMat34Mul = NULL;
static void** g_ppRenderer = NULL;

/* Slung multi-part weapon attachment repair offsets */
static int32_t  g_offEntityRenderObjs = -1;
static int32_t  g_offListU32Data = -1;
static int32_t  g_offListU32Count = -1;
static int32_t  g_offRendererRoPool = -1;
static int32_t  g_offRendererRenderOptions = -1;
static int32_t  g_offRenderOptionsPlans = -1;
static int32_t  g_offRenderOptionsNvg = -1;
static int32_t  g_offListRoData = -1;
static int32_t  g_offListRoCount = -1;
static uint32_t g_szRenderObject = 0;
static int32_t  g_offRoAttachToNode = -1;
static int32_t  g_offRoTemplate = -1;
static int32_t  g_offRoTmplAttachSlot = -1;
static int32_t  g_offAnimMgrSkeleton = -1;
static int32_t  g_offSkelNumNodes = -1;
static int32_t  g_offSkelAttachments = -1;
static int32_t  g_offListSkelData = -1;
static int32_t  g_offListSkelCount = -1;
static uint32_t g_szSkeletonNode = 0;
static int32_t  g_offNodeMatLocal = -1;
static int32_t  g_offNodeMatGlobal = -1;
static int32_t  g_offNodeName = -1;
static int32_t  g_offNodeParentId = -1;
static int32_t  g_offNodeParentPtr = -1;
static bool     g_attachFixReady = false;
static bool     g_topoFixReady = false;

static void*  g_pAnimLibrary = NULL;
static void** g_ppSelectedHuman = NULL;
static void** g_ppHumanClientType = NULL;
static void** g_ppHumanServerType = NULL;
static void** g_ppGameClient = NULL;
static void** g_ppGameServer = NULL;
static void** g_ppGameInput = NULL;
static FnGetSelectedHuman g_fnGetSelectedHuman = NULL;

static int32_t g_offEntityPool = -1;
static int32_t g_offGameCommonTime = -1;
static int32_t g_offEntityId = -1;
static int32_t g_offEntityTemplate = -1;
static int32_t g_offEntityHealth = -1;
static int32_t g_offEntityOrigin = -1;
static int32_t g_offEntityAnimMgr = -1;
static int32_t g_offHumanTmplType = -1;
static int64_t g_humanGoodGuy = 0;
static bool    g_goodGuyReady = false;

static int32_t g_offAnimLibList = -1;
static int32_t g_offAnimListData = -1;
static int32_t g_offAnimListCount = -1;
static int32_t g_offRunListData = -1;
static int32_t g_offRunListCount = -1;
static int32_t g_offAnimInfoName = -1;
static int32_t g_offAnimInfoSpeed = -1;
static int32_t g_offAnimInfoMoveSpeed = -1;
static int32_t g_offHashedStrPtr = -1;
static uint32_t g_sizeAnimInfo = 0;

static int32_t g_offAnimMgrRunning = -1;
static int32_t g_offRunAnimName = -1;
static int32_t g_offRunAnimClipTime = -1;
static int32_t g_offRunAnimClipEndTime = -1;
static int32_t g_offRunAnimSpeed = -1;
static int32_t g_offStaticStrBuf = -1;
static int32_t g_offStaticStrHash = -1;
static int32_t g_offStaticStr32Buf = -1;

static int32_t g_offHumanId = -1;
static int32_t g_offHumanIdName = -1;
static int32_t g_offHumanOwnerMask = -1;
static int32_t g_offHumanControlable = -1;
static int32_t g_offHumanMountedId = -1;
static int32_t g_offHumanSuspicion = -1;
static int32_t g_offHumanClientAimDir = -1;
static int32_t g_offHumanInDarkness = -1;
static int32_t g_offHumanHasNvg = -1;
static int32_t g_offHumanHasPermNvg = -1;

/* Optional Roster / Squad name lookup bindings */
static void*    g_pRosterSquads = NULL;
static int32_t  g_offListSquadData = -1;
static int32_t  g_offListSquadCount = -1;
static int32_t  g_offSquadName = -1;
static int32_t  g_offSquadNumRoster = -1;
static int32_t  g_offSquadRoster = -1;
static int32_t  g_offTrooperId = -1;
static uint32_t g_szRosterTrooper = 0;
static bool     g_rosterReady = false;

/* Keep-Ready-Until-Contact & wall-barrel-fold offsets & eEquipmentState values */
static int32_t g_offHumanServerBrain = -1;
static int32_t g_offBrainCurrentTarget = -1;
static int32_t g_offStateEqpSlot = -1;
static int32_t g_offStateEqpState = -1;
static int32_t g_offStateAimDir = -1;
static int32_t g_offStateLosBlocker = -1;
static int32_t g_offStateCrouched = -1;
static int32_t g_offStateSprinting = -1;
static int32_t g_offStateBlindfire = -1;
static int32_t g_offStateJustFired = -1;
static int32_t g_offStateCommand = -1;
static int32_t g_offEntityAnimSet = -1;
static int32_t g_offAnimSetName = -1;
static int32_t g_cmdMelee = -1;

/* Equipped item type checks (eEquipmentState 3..6 are overloaded across firearms, grenades & tools) */
static int32_t  g_offHumanInventory = -1;
static int32_t  g_offHumanEquippedItem = -1;
static int32_t  g_offHumanEquippedSlot = -1;
static int32_t  g_offEqpClientItem = -1;
static uint32_t g_szEquipmentClient = 0;
static int32_t  g_offEqpTmplType = -1;
static int32_t  g_eqpTypeFirearm = -1;
static int32_t  g_invNumValues = 27;
static int32_t  g_invMountedGun = -1;
static bool     g_eqpTypeReady = false;

/* Wall raycast bindings (CollisionWorld::RaycastClosestHit with COL_VISION_BLOCK) */
static FnRaycastClosestHit g_fnRaycastClosestHit = NULL;
static int32_t  g_offGameCommonColWorld = -1;
static int32_t  g_offRayParamsOrigin = -1;
static int32_t  g_offRayParamsDir = -1;
static int32_t  g_offRayParamsDist = -1;
static int32_t  g_offRayParamsFlags = -1;
static int32_t  g_offRayParamsIgnore = -1;
static int32_t  g_offRayResultBlocking = -1;
static int64_t  g_colVisionBlock = 0;
static bool     g_raycastReady = false;

/* Co-op sync bindings (silent \x01HS chat packets, zero HUD spam) */
static int32_t  g_offGameClientServer = -1;
static int32_t  g_offGcServerState = -1;
static int32_t  g_offGameClientChatMsgs = -1;
static int32_t  g_offGameClientNumChatMsgs = -1;
static int32_t  g_offChatMsgTxt = -1;
static int32_t  g_offGameServerClients = -1;
static int32_t  g_offServerClientState = -1;
static uint32_t g_szChatMsg = 0;
static uint32_t g_szServerClient = 0;
static bool     g_coopSyncReady = false;

static char     g_coopOut[COOP_OUT_CAP][COOP_MSG_LEN];
static int      g_coopOutHead = 0;
static int      g_coopOutTail = 0;
static uint32_t g_coopLastSendTick = 0;
static uint32_t g_coopLastSyncScanTick = 0;
static bool     g_coopForceBroadcast = false;

static int32_t g_eqpFirearmGuarded = -1;
static int32_t g_eqpFirearmGuardedToReadied = -1;
static int32_t g_eqpFirearmReadied = -1;
static int32_t g_eqpFirearmReadiedToGuarded = -1;
static int32_t g_eqpFirearmReadiedToFiring = -1;
static int32_t g_eqpFirearmFiring = -1;
static bool    g_keepReadySymbolsOk = false;

/* Optional ImGui panel symbols */
static bool g_imguiReady = false;
static void** g_ppImGuiCtx = NULL;
static FnImGuiBegin g_igBegin = NULL;
static FnImGuiEnd g_igEnd = NULL;
static FnImGuiText g_igText = NULL;
static FnImGuiTextColored g_igTextColored = NULL;
static FnImGuiButton g_igButton = NULL;
static FnImGuiSameLine g_igSameLine = NULL;
static FnImGuiSeparator g_igSeparator = NULL;
static FnImGuiCheckbox g_igCheckbox = NULL;
static FnImGuiSliderScalar g_igSliderScalar = NULL;
static FnImGuiPushStyleColorU32 g_igPushStyleCol = NULL;
static FnImGuiPopStyleColor     g_igPopStyleCol  = NULL;
static FnImGuiPushStyleVarFloat g_igPushStyleVar = NULL;
static FnImGuiPopStyleVar       g_igPopStyleVar  = NULL;
static int32_t g_igWinFlags = 0;
static int32_t g_igDataTypeFloat = 8;

/* Optional Keep Ready HUD red diamond indicator bindings (ImGui DrawList + Camera projection) */
static bool    g_krHudAvailable = false;
static void**  g_ppGameGUI = NULL;
static FnIsAnyMenuOpened g_fnIsAnyMenuOpened = NULL;
static void*   g_radialMenuItem = NULL;
static FnDrawPushClipRect g_fnDrawPushClipRect = NULL;
static FnDrawPopClipRect g_fnDrawPopClipRect = NULL;
static FnDrawAddConvexPolyFilled g_fnDrawAddConvexPolyFilled = NULL;
static FnDrawAddPolyline g_fnDrawAddPolyline = NULL;
static int32_t g_offGameClientCamera = -1;
static int32_t g_offCameraMatView = -1;
static int32_t g_offCameraMatProj = -1;
static int32_t g_offImGuiCtxIO = -1;
static int32_t g_offImGuiCtxCurrentWin = -1;
static int32_t g_offImGuiIODisplaySize = -1;
static int32_t g_offImGuiIOWantMouse = -1;
static int32_t g_offImGuiIOWantKey   = -1;
static int32_t g_offImGuiWinDrawList = -1;
static bool    g_capturingInput      = false;
static int32_t g_imguiOverlayFlags = 0;
static int32_t g_imguiDrawFlagsClosed = 1;

/* ImGuiCol_ & ImGuiStyleVar_ indices resolved dynamically from PDB */
static int32_t g_igColText = -1, g_igColWinBg = -1, g_igColBorder = -1;
static int32_t g_igColTitleBg = -1, g_igColTitleBgAct = -1, g_igColTitleBgCol = -1;
static int32_t g_igColFrameBg = -1, g_igColFrameBgHov = -1, g_igColFrameBgAct = -1;
static int32_t g_igColCheckMark = -1, g_igColSliderGrab = -1, g_igColSliderAct = -1;
static int32_t g_igColBtn = -1, g_igColBtnHov = -1, g_igColBtnAct = -1;
static int32_t g_igColSep = -1, g_igColScrollBg = -1, g_igColScrollGrab = -1;
static int32_t g_igVarWinRnd = -1, g_igVarFrameRnd = -1, g_igVarGrabRnd = -1;
static int32_t g_igVarWinBorder = -1, g_igVarFrameBorder = -1;

/* Optional self-contained Look-At / Strafe / Slice-the-Pie aim-order detection bindings */
static void**   g_ppActionWpClientType         = NULL;
static int32_t  g_offHumanServerActionWaypoints = -1;
static int32_t  g_offHumanServerLookLockOwner  = -1;
static int32_t  g_offHumanServerMoveFlags      = -1;
static int32_t  g_offActionWpServerAction      = -1;
static int32_t  g_offActionWpClientAction      = -1;
static int32_t  g_offActionType                = -1;
static int32_t  g_offActionOwnerId             = -1;
static int32_t  g_offListPtrPtr                = -1;
static int32_t  g_offListPtrElements           = -1;
static int64_t  g_actionLookAtDir              = -1;
static int64_t  g_actionLookAtDirLocked        = -1;
static int64_t  g_actionLookAtPoint            = -1;
static int64_t  g_moveFlagLockViewDir          = -1;
static int64_t  g_moveFlagLockAimDir           = -1;

/* Cached custom KHM::sAnimationInfo* pointers & base speeds */
static void* g_clips[CLIP_COUNT] = {0};
static float g_clipBaseSpeed[CLIP_COUNT] = {0};
static float g_clipBaseMoveSpeed[CLIP_COUNT] = {0};
static bool  g_clipsResolved = false;

/* Active Human_Client + handle context stack during SetPrimaryAnimation / SetSecondaryAnimation */
#define CTX_STACK_MAX 16
static void*       g_ctxHumanStack[CTX_STACK_MAX];
static const char* g_ctxHandleStack[CTX_STACK_MAX];
static int g_ctxDepth = 0;

/* Tracked friendly units in the current mission (strictly entity IDs — never stale pointers!) */
#define MAX_TRACKED_UNITS 64
typedef struct {
    uint32_t  entityId;
    uint32_t  humanId;        /* stable per-trooper key (name hash or entityId fallback) */
    char      unitName[48];   /* e.g. "SPOCK", "SKIPPY" */
    char      teamName[32];   /* e.g. "PewPew" */
    bool      nameResolved;
    int32_t   stance;         /* STANCE_INHERIT (-1), STANCE_LOW_READY (0), STANCE_HIGH_READY (1), STANCE_HIGH_PORT (2) */
    int32_t   keepReadyMode;  /* -1 = inherit global, 0 = off, 1 = on */
    int32_t   tacSprintMode;  /* -1 = inherit global, 0 = off, 1 = on */
    int32_t   meleeStyleMode; /* -1 = inherit global, 0 = Vanilla, 1 = Muzzle Strike */
    int32_t   cantAimMode;    /* -1 = inherit global, 0 = Off, 1 = Auto (NVG/Dark), 2 = On */
    bool      lastCantActive; /* detects live NVG/darkness transitions for immediate pose refresh */
    int32_t   lastGameTimeMs; /* detects replay rewind/restart */
    int32_t   lastStatePacketMs; /* detects stationary delta-compression stall */
    int32_t   contactUntilMs; /* game-time post-contact grace timer (pause/slow-mo/replay safe!) */
    bool      holdingGuarded; /* true while Keep Ready is actively holding weapon in GUARDED */
    int32_t   transUntilMs;   /* game-time smooth lower/raise transition window */
    bool      transToGuarded; /* true = lowering to ready, false = raising to shoot */
    uint8_t   curEqpOvr;      /* latest EQP_OVR_* applied in live mission (for replay recording) */
    /* Layer 1 True Low Ready vs active target-aiming & teammate-flagging state */
    bool      isAimingAtTarget;   /* true while acquiring/firing at a shoot target or under DWC */
    int32_t   aimHoldUntilMs;     /* game-time post-engagement follow-through grace */
    bool      isNonReadyState;    /* true while crouched, sprinting, blindfire, reloading, or non-firearm */
    bool      isCrouched;         /* cached crouched flag so standing troopers can aim over crouched teammates */
    bool      wallBlocked;        /* cached wall-barrel obstruction state for stationary live tick */
    bool      flaggingTeammate;   /* true while a standing teammate is in our muzzle lane (forces muzzle-up High Ready) */
    int32_t   teammateHoldUntilMs;/* brief hysteresis grace when teammate clears muzzle lane */
    bool      pendingAimRefresh;  /* deferred post-OnNewStateReceived pose sync */
    /* Muzzle-strike variation state */
    bool      meleeInProgress;  /* true while sHumanState::command == HUMAN_CMD_MELEE */
    bool      meleeFromReady;   /* latched at melee entry: true = Layer 2 Ready strike, false = Aim/LR thump */
    bool      meleeFromDepLr;   /* latched at melee entry: true = Layer 1 True Low Ready */
    bool      meleeFromCantLr;  /* latched at melee entry: true = Layer 1 Canted True Low Ready */
    bool      meleeCanted;      /* latched at melee entry: true = rifle Canted Aim active */
    int32_t   meleePriStance;   /* latched effective primary stance at melee entry (preserves teammate HR) */
    int32_t   lastMeleeEndMs;   /* last game-time HUMAN_CMD_MELEE was active */
    int32_t   reloadHoldUntilMs;/* post-reload / crouch-stand-up grace before lowering to Ready */
    int32_t   prevOrigEqpState; /* previous tick's server eEquipmentState before melee */
    /* Co-op remote partner state */
    bool      isRemoteSynced;
    int32_t   remotePrimary;
    int32_t   remotePistol;
    bool      remoteKeepReady;
    bool      remoteTacSprint;
    int32_t   remoteMeleeStyle;
    bool      remoteDepressedLr;
    bool      remoteTeammateHr;
    int32_t   remoteCantMode;
    int32_t   remoteCantPriority;
    /* Co-op last-sent cache for locally-controlled units */
    int32_t   lastSentPrimary;
    int32_t   lastSentPistol;
    int32_t   lastSentKeepReady;
    int32_t   lastSentTacSprint;
    int32_t   lastSentMeleeStyle;
    int32_t   lastSentDepressedLr;
    int32_t   lastSentTeammateHr;
    int32_t   lastSentCantMode;
    int32_t   lastSentCantPriority;
    /* Replay recorder & playback change-detection caches */
    int32_t   lastRecPri;
    int32_t   lastRecPis;
    int32_t   lastRecKr;
    int32_t   lastRecTs;
    int32_t   lastRecOvr;
    int32_t   lastRecMs;
    int32_t   lastRecMf;
    int32_t   lastRecAimFlags;
    int32_t   lastPlayPri;
    int32_t   lastPlayPis;
    int32_t   lastPlayKr;
    int32_t   lastPlayTs;
    int32_t   lastPlayOvr;
    int32_t   lastPlayAimFlags;
} TrackedUnit;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint8_t  masterEnabled;    /* bit0=masterEnabled, bit1=hasDepressedFlag, bit2=globalDepressedLowReady */
    uint8_t  globalPrimary;
    uint8_t  globalPistol;
    uint8_t  globalTacSprint;
    uint8_t  globalKeepReady;
    uint8_t  globalMeleeStyle; /* 0 = legacy v2 (use local), 1 = Vanilla, 2 = Muzzle Strike */
    uint16_t animSpeedPct;
    uint32_t eventCount;
} ReplayHeader;

typedef struct {
    int32_t  timeMs;
    uint32_t entityId;
    uint8_t  priStance;
    uint8_t  pisStance;
    uint8_t  keepReady;
    uint8_t  tacSprint;
    uint8_t  eqpOvr;
    uint8_t  meleeStyle; /* 0 = legacy/inherit, 1 = Vanilla, 2 = Muzzle Strike */
    uint8_t  meleeFlags; /* bit0=latched, bit1=fromReady, bit2=fromDepLr, bit3=fromCantLr, bit4=canted, bit5=hasExt */
    uint8_t  aimFlags;   /* bit0=hasAimFlags, bit1=depressedLR, bit2=aiming, bit3=flagging, bit4=cantActive, bit5=undercover, bit6=hasUndercover */
} ReplayEvent;

static ReplayEvent  g_recEvents[REPLAY_MAX_EVENTS];
static uint32_t     g_recCount = 0;

static bool         g_playHasData = false;
static ReplayHeader g_playHeader;
static ReplayEvent  g_playEvents[REPLAY_MAX_EVENTS];
static uint32_t     g_playCount = 0;
static float        g_appliedAnimSpeed = 0.0f;

static TrackedUnit g_units[MAX_TRACKED_UNITS];
static int g_unitCount = 0;
static ULONGLONG g_lastPoolScanMs = 0;

/* Edge-triggered key & modifier combo state */
static bool g_prevCycleDown       = false;
static bool g_prevCycleComboDown  = false;
static bool g_prevGCycleDown      = false;
static bool g_prevGCycleComboDown = false;
static bool g_prevPanelDown       = false;
static bool g_prevPanelComboDown  = false;
static bool g_prevKeepDown        = false;
static bool g_prevKeepComboDown   = false;
static bool g_prevKeepAllDown     = false;
static bool g_prevKeepAllComboDown = false;
static bool g_prevCantDown        = false;
static bool g_prevCantComboDown   = false;
static bool g_prevCantAllDown     = false;
static bool g_prevCantAllComboDown = false;
static bool g_prevCtrlDown        = false;
static bool g_prevShiftDown       = false;
static bool g_prevAltDown         = false;

/* Brief status message in ImGui panel */
static char g_statusMsg[128] = {0};
static ULONGLONG g_statusUntilMs = 0;

static void set_status(const char* msg) {
    snprintf(g_statusMsg, sizeof(g_statusMsg), "%s", msg ? msg : "");
    g_statusUntilMs = GetTickCount64() + 3000ULL;
}

static void vk_to_label(int vk, char* out, size_t outSz) {
    if (vk <= 0) {
        snprintf(out, outSz, "None");
        return;
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        snprintf(out, outSz, "%c", (char)vk);
        return;
    }
    if (vk >= VK_F1 && vk <= VK_F12) {
        snprintf(out, outSz, "F%d", (vk - VK_F1) + 1);
        return;
    }
    snprintf(out, outSz, "0x%02X", vk);
}

/* --- Safe entity pool lookup --- */

static bool is_ctrl_vk(int vk)  { return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL; }
static bool is_shift_vk(int vk) { return vk == VK_SHIFT   || vk == VK_LSHIFT   || vk == VK_RSHIFT;   }
static bool is_alt_vk(int vk)   { return vk == VK_MENU    || vk == VK_LMENU    || vk == VK_RMENU;    }

static int clamp_mod_choice(int m) {
    return (m >= 0 && m < MODIFIER_CHOICE_COUNT) ? m : 0;
}

static void decode_modifier_choice(int choice, bool* outCtrl, bool* outShift, bool* outAlt) {
    bool c = false, s = false, a = false;
    switch (choice) {
        case 1: c = true; break;
        case 2: s = true; break;
        case 3: a = true; break;
        case 4: c = true; s = true; break;
        case 5: c = true; a = true; break;
        case 6: s = true; a = true; break;
        case 7: c = true; s = true; a = true; break;
        default: break;
    }
    if (outCtrl)  *outCtrl  = c;
    if (outShift) *outShift = s;
    if (outAlt)   *outAlt   = a;
}

static void format_hotkey_label(int vk, int modChoice, char* out, size_t outSz) {
    char keyBuf[16];
    vk_to_label(vk, keyBuf, sizeof(keyBuf));
    bool c = false, s = false, a = false;
    decode_modifier_choice(modChoice, &c, &s, &a);
    bool addC = c && !is_ctrl_vk(vk);
    bool addS = s && !is_shift_vk(vk);
    bool addA = a && !is_alt_vk(vk);
    snprintf(out, outSz, "%s%s%s%s",
             addC ? "Ctrl+" : "",
             addS ? "Shift+" : "",
             addA ? "Alt+" : "",
             keyBuf);
}

static bool eval_hotkey_combo(int vk, int modChoice,
                              bool ctrlDown, bool shiftDown, bool altDown,
                              bool ctrlJustDown, bool shiftJustDown, bool altJustDown,
                              bool* prevKeyDown, bool* prevComboDown) {
    bool keyDown = (vk > 0) && ((GetAsyncKeyState(vk) & 0x8000) != 0);
    bool keyJustDown = keyDown && !(*prevKeyDown);

    bool modCtrl = false, modShift = false, modAlt = false;
    decode_modifier_choice(modChoice, &modCtrl, &modShift, &modAlt);
    bool needCtrl  = modCtrl  && !is_ctrl_vk(vk);
    bool needShift = modShift && !is_shift_vk(vk);
    bool needAlt   = modAlt   && !is_alt_vk(vk);

    bool ctrlOk  = is_ctrl_vk(vk)  ? true : (ctrlDown  == needCtrl);
    bool shiftOk = is_shift_vk(vk) ? true : (shiftDown == needShift);
    bool altOk   = is_alt_vk(vk)   ? true : (altDown   == needAlt);

    bool comboDown = (vk > 0) && keyDown && ctrlOk && shiftOk && altOk;
    bool anyReqJustDown = keyJustDown ||
                          (needCtrl  && ctrlJustDown) ||
                          (needShift && shiftJustDown) ||
                          (needAlt   && altJustDown);
    bool triggered = comboDown && !(*prevComboDown) && anyReqJustDown;

    *prevKeyDown   = keyDown;
    *prevComboDown = comboDown;
    return triggered;
}

static void* entity_get_type(const void* entity) {
    if (!entity) return NULL;
    void* const* vtbl = *(void* const* const*)entity;
    if (!vtbl || !vtbl[1]) return NULL;
    FnGetType fn = (FnGetType)vtbl[1];
    return fn(entity);
}

static void* pool_lookup_human(void* gameClient, uint32_t entityId) {
    if (!gameClient || entityId == 0 || entityId >= ENTITY_POOL_CAP || g_offEntityPool < 0) return NULL;
    void** pool = (void**)((uint8_t*)gameClient + g_offEntityPool);
    void* ent = pool[entityId];
    if (!ent) return NULL;
    if (g_ppHumanClientType && *g_ppHumanClientType) {
        if (entity_get_type(ent) != *g_ppHumanClientType) return NULL;
    }
    return ent;
}

static void* pool_lookup_human_server(uint32_t entityId) {
    if (!g_ppGameServer || !*g_ppGameServer || entityId == 0 || entityId >= ENTITY_POOL_CAP || g_offEntityPool < 0) return NULL;
    void** pool = (void**)((uint8_t*)(*g_ppGameServer) + g_offEntityPool);
    void* ent = pool[entityId];
    if (!ent) return NULL;
    if (g_ppHumanServerType && *g_ppHumanServerType) {
        if (entity_get_type(ent) != *g_ppHumanServerType) return NULL;
    }
    return ent;
}

/* --- Settings persistence --- */

static float clamp_anim_speed(float v) {
    if (v < ANIM_SPEED_MIN) return ANIM_SPEED_MIN;
    if (v > ANIM_SPEED_MAX) return ANIM_SPEED_MAX;
    return v;
}

static float clamp_ready_delay(float v) {
    if (v < READY_DELAY_MIN_SEC) return READY_DELAY_MIN_SEC;
    if (v > READY_DELAY_MAX_SEC) return READY_DELAY_MAX_SEC;
    return v;
}

static float clamp_f(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int32_t get_aim_hold_ms(void) {
    return (int32_t)lroundf(clamp_f(g_optAimHoldSec, AIM_HOLD_MIN_SEC, AIM_HOLD_MAX_SEC) * 1000.0f);
}

static int32_t get_transition_ms(void) {
    float spd = clamp_anim_speed(g_optAnimSpeed);
    int32_t ms = (int32_t)(TRANSITION_BASE_MS / spd + 0.5f);
    if (ms < 80) ms = 80;
    if (ms > 1000) ms = 1000;
    return ms;
}

static void load_settings(void) {
    if (g_iniPath[0] == L'\0') return;
    g_optMasterEnabled     = GetPrivateProfileIntW(L"General", L"master_enabled", 1, g_iniPath) != 0;
    g_optDepressedLowReady = GetPrivateProfileIntW(L"General", L"depressed_low_ready", 1, g_iniPath) != 0;
    g_optDepressedTarget   = (int)GetPrivateProfileIntW(L"General", L"depressed_lr_target", 0, g_iniPath);
    if (g_optDepressedTarget < 0 || g_optDepressedTarget > 2) g_optDepressedTarget = 0;
    g_optLookAtRaisesAim   = GetPrivateProfileIntW(L"General", L"look_at_raises_aim", 0, g_iniPath) != 0;
    g_optAimHoldSec        = clamp_f((float)GetPrivateProfileIntW(L"General", L"aim_hold_ms", 600, g_iniPath) / 1000.0f, AIM_HOLD_MIN_SEC, AIM_HOLD_MAX_SEC);
    g_optTeammateHighReady = GetPrivateProfileIntW(L"General", L"teammate_high_ready", 1, g_iniPath) != 0;
    g_optTeammateRange     = clamp_f((float)GetPrivateProfileIntW(L"General", L"teammate_flag_range_cm", 650, g_iniPath) / 100.0f, TEAMMATE_RANGE_MIN, TEAMMATE_RANGE_MAX);
    g_optTeammateStance    = (int)GetPrivateProfileIntW(L"General", L"teammate_flag_stance", 0, g_iniPath);
    if (g_optTeammateStance < 0 || g_optTeammateStance > 2) g_optTeammateStance = 0;
    g_optIgnoreCrouchedTm  = GetPrivateProfileIntW(L"General", L"ignore_crouched_teammates", 1, g_iniPath) != 0;
    g_optWallAutoFold      = GetPrivateProfileIntW(L"General", L"wall_auto_fold", 1, g_iniPath) != 0;
    g_optWallFoldDist      = clamp_f((float)GetPrivateProfileIntW(L"General", L"wall_fold_dist_cm", 88, g_iniPath) / 100.0f, WALL_FOLD_MIN_DIST, WALL_FOLD_MAX_DIST);
    g_optGlobalPrimary     = (int)GetPrivateProfileIntW(L"General", L"global_primary", STANCE_HIGH_READY, g_iniPath);
    g_optGlobalPistol      = (int)GetPrivateProfileIntW(L"General", L"global_pistol",  PISTOL_HIGH_READY, g_iniPath);
    g_optTacSprintGlob = GetPrivateProfileIntW(L"General", L"tac_sprint_global", 1, g_iniPath) != 0;
    g_optAnimSpeed     = clamp_anim_speed((float)GetPrivateProfileIntW(L"General", L"anim_speed_pct", 125, g_iniPath) / 100.0f);
    g_optReadyDelaySec = clamp_ready_delay((float)GetPrivateProfileIntW(L"General", L"ready_up_delay_ms", 1500, g_iniPath) / 1000.0f);
    g_optCycleVk        = (int)GetPrivateProfileIntW(L"General", L"cycle_vk",          'J', g_iniPath);
    g_optCycleMod       = clamp_mod_choice((int)GetPrivateProfileIntW(L"General", L"cycle_mod", 0, g_iniPath));
    g_optGlobalCycleVk  = (int)GetPrivateProfileIntW(L"General", L"global_cycle_vk",   'J', g_iniPath);
    g_optGlobalCycleMod = clamp_mod_choice((int)GetPrivateProfileIntW(L"General", L"global_cycle_mod", 2, g_iniPath));
    g_optPanelVk        = (int)GetPrivateProfileIntW(L"General", L"panel_vk",          'K', g_iniPath);
    g_optPanelMod       = clamp_mod_choice((int)GetPrivateProfileIntW(L"General", L"panel_mod", 0, g_iniPath));
    g_optKeepReadyVk    = (int)GetPrivateProfileIntW(L"General", L"keep_ready_vk",     'L', g_iniPath);
    g_optKeepReadyMod   = clamp_mod_choice((int)GetPrivateProfileIntW(L"General", L"keep_ready_mod", 0, g_iniPath));
    g_optKeepReadyAllVk = (int)GetPrivateProfileIntW(L"General", L"keep_ready_all_vk", 0, g_iniPath);
    g_optKeepReadyAllMod = clamp_mod_choice((int)GetPrivateProfileIntW(L"General", L"keep_ready_all_mod", 0, g_iniPath));
    g_optCantVk         = (int)GetPrivateProfileIntW(L"General", L"cant_vk", 'C', g_iniPath);
    g_optCantMod        = clamp_mod_choice((int)GetPrivateProfileIntW(L"General", L"cant_mod", 0, g_iniPath));
    g_optCantAllVk      = (int)GetPrivateProfileIntW(L"General", L"cant_all_vk", 'C', g_iniPath);
    g_optCantAllMod     = clamp_mod_choice((int)GetPrivateProfileIntW(L"General", L"cant_all_mod", 2, g_iniPath));
    g_optGlobalCantMode = (int)GetPrivateProfileIntW(L"General", L"cant_mode_global", CANT_AUTO, g_iniPath);
    if (g_optGlobalCantMode < CANT_OFF || g_optGlobalCantMode > CANT_ON) g_optGlobalCantMode = CANT_AUTO;
    g_optCantPriority    = (int)GetPrivateProfileIntW(L"General", L"cant_priority", 0, g_iniPath);
    if (g_optCantPriority == 2) g_optCantPriority = 1; /* migrate legacy v1.0 Full Canted Aim value */
    if (g_optCantPriority < 0 || g_optCantPriority > 1) g_optCantPriority = 0;
    g_optCantAutoTrigger = (int)GetPrivateProfileIntW(L"General", L"cant_auto_trigger", 0, g_iniPath);
    if (g_optCantAutoTrigger < 0 || g_optCantAutoTrigger > 4) g_optCantAutoTrigger = 0;
    g_optShowCantIndicator = GetPrivateProfileIntW(L"General", L"show_cant_indicator", 1, g_iniPath) != 0;
    g_optIndicatorScale    = clamp_f((float)GetPrivateProfileIntW(L"General", L"indicator_scale_pct", 100, g_iniPath) / 100.0f, IND_SCALE_MIN, IND_SCALE_MAX);
    g_optKeepReadyGlob = GetPrivateProfileIntW(L"General", L"keep_ready_global", 0, g_iniPath) != 0;
    g_optShowKeepReadyIndicator = GetPrivateProfileIntW(L"General", L"show_keep_ready_indicator", 1, g_iniPath) != 0;
    {
        int defStyle = (GetPrivateProfileIntW(L"General", L"melee_variations", 1, g_iniPath) != 0)
            ? MELEE_STYLE_MUZZLE_STRIKE : MELEE_STYLE_VANILLA;
        g_optMeleeStyle = (int)GetPrivateProfileIntW(L"General", L"melee_style", defStyle, g_iniPath);
        if (g_optMeleeStyle < 0 || g_optMeleeStyle > 1) g_optMeleeStyle = MELEE_STYLE_MUZZLE_STRIKE;
    }
    g_optShowPanel     = GetPrivateProfileIntW(L"General", L"show_panel",     0, g_iniPath) != 0;

    if (g_optGlobalPrimary < 0 || g_optGlobalPrimary > STANCE_LOW_READY) g_optGlobalPrimary = STANCE_HIGH_READY;
    if (g_optGlobalPistol  < 0 || g_optGlobalPistol  > PISTOL_LOW_READY) g_optGlobalPistol  = PISTOL_HIGH_READY;
}

static void save_settings(void) {
    if (g_iniPath[0] == L'\0') return;
    wchar_t buf[32];
    WritePrivateProfileStringW(L"General", L"master_enabled", g_optMasterEnabled ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"General", L"depressed_low_ready", g_optDepressedLowReady ? L"1" : L"0", g_iniPath);
    swprintf(buf, 32, L"%d", g_optDepressedTarget);
    WritePrivateProfileStringW(L"General", L"depressed_lr_target", buf, g_iniPath);
    WritePrivateProfileStringW(L"General", L"look_at_raises_aim", g_optLookAtRaisesAim ? L"1" : L"0", g_iniPath);
    swprintf(buf, 32, L"%d", get_aim_hold_ms());
    WritePrivateProfileStringW(L"General", L"aim_hold_ms", buf, g_iniPath);
    WritePrivateProfileStringW(L"General", L"teammate_high_ready", g_optTeammateHighReady ? L"1" : L"0", g_iniPath);
    swprintf(buf, 32, L"%d", (int)lroundf(clamp_f(g_optTeammateRange, TEAMMATE_RANGE_MIN, TEAMMATE_RANGE_MAX) * 100.0f));
    WritePrivateProfileStringW(L"General", L"teammate_flag_range_cm", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optTeammateStance);
    WritePrivateProfileStringW(L"General", L"teammate_flag_stance", buf, g_iniPath);
    WritePrivateProfileStringW(L"General", L"ignore_crouched_teammates", g_optIgnoreCrouchedTm ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"General", L"wall_auto_fold", g_optWallAutoFold ? L"1" : L"0", g_iniPath);
    swprintf(buf, 32, L"%d", (int)lroundf(clamp_f(g_optWallFoldDist, WALL_FOLD_MIN_DIST, WALL_FOLD_MAX_DIST) * 100.0f));
    WritePrivateProfileStringW(L"General", L"wall_fold_dist_cm", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optGlobalPrimary);
    WritePrivateProfileStringW(L"General", L"global_primary", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optGlobalPistol);
    WritePrivateProfileStringW(L"General", L"global_pistol", buf, g_iniPath);
    WritePrivateProfileStringW(L"General", L"tac_sprint_global", g_optTacSprintGlob ? L"1" : L"0", g_iniPath);
    swprintf(buf, 32, L"%d", (int)lroundf(clamp_anim_speed(g_optAnimSpeed) * 100.0f));
    WritePrivateProfileStringW(L"General", L"anim_speed_pct", buf, g_iniPath);
    swprintf(buf, 32, L"%d", (int)lroundf(clamp_ready_delay(g_optReadyDelaySec) * 1000.0f));
    WritePrivateProfileStringW(L"General", L"ready_up_delay_ms", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optCycleVk);
    WritePrivateProfileStringW(L"General", L"cycle_vk", buf, g_iniPath);
    swprintf(buf, 32, L"%d", clamp_mod_choice(g_optCycleMod));
    WritePrivateProfileStringW(L"General", L"cycle_mod", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optGlobalCycleVk);
    WritePrivateProfileStringW(L"General", L"global_cycle_vk", buf, g_iniPath);
    swprintf(buf, 32, L"%d", clamp_mod_choice(g_optGlobalCycleMod));
    WritePrivateProfileStringW(L"General", L"global_cycle_mod", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optPanelVk);
    WritePrivateProfileStringW(L"General", L"panel_vk", buf, g_iniPath);
    swprintf(buf, 32, L"%d", clamp_mod_choice(g_optPanelMod));
    WritePrivateProfileStringW(L"General", L"panel_mod", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optKeepReadyVk);
    WritePrivateProfileStringW(L"General", L"keep_ready_vk", buf, g_iniPath);
    swprintf(buf, 32, L"%d", clamp_mod_choice(g_optKeepReadyMod));
    WritePrivateProfileStringW(L"General", L"keep_ready_mod", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optKeepReadyAllVk);
    WritePrivateProfileStringW(L"General", L"keep_ready_all_vk", buf, g_iniPath);
    swprintf(buf, 32, L"%d", clamp_mod_choice(g_optKeepReadyAllMod));
    WritePrivateProfileStringW(L"General", L"keep_ready_all_mod", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optCantVk);
    WritePrivateProfileStringW(L"General", L"cant_vk", buf, g_iniPath);
    swprintf(buf, 32, L"%d", clamp_mod_choice(g_optCantMod));
    WritePrivateProfileStringW(L"General", L"cant_mod", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optCantAllVk);
    WritePrivateProfileStringW(L"General", L"cant_all_vk", buf, g_iniPath);
    swprintf(buf, 32, L"%d", clamp_mod_choice(g_optCantAllMod));
    WritePrivateProfileStringW(L"General", L"cant_all_mod", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optGlobalCantMode);
    WritePrivateProfileStringW(L"General", L"cant_mode_global", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optCantPriority);
    WritePrivateProfileStringW(L"General", L"cant_priority", buf, g_iniPath);
    swprintf(buf, 32, L"%d", g_optCantAutoTrigger);
    WritePrivateProfileStringW(L"General", L"cant_auto_trigger", buf, g_iniPath);
    WritePrivateProfileStringW(L"General", L"show_cant_indicator", g_optShowCantIndicator ? L"1" : L"0", g_iniPath);
    swprintf(buf, 32, L"%d", (int)lroundf(clamp_f(g_optIndicatorScale, IND_SCALE_MIN, IND_SCALE_MAX) * 100.0f));
    WritePrivateProfileStringW(L"General", L"indicator_scale_pct", buf, g_iniPath);
    WritePrivateProfileStringW(L"General", L"keep_ready_global", g_optKeepReadyGlob ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"General", L"show_keep_ready_indicator", g_optShowKeepReadyIndicator ? L"1" : L"0", g_iniPath);
    swprintf(buf, 32, L"%d", g_optMeleeStyle);
    WritePrivateProfileStringW(L"General", L"melee_style", buf, g_iniPath);
    WritePrivateProfileStringW(L"General", L"show_panel", g_optShowPanel ? L"1" : L"0", g_iniPath);
}

static int32_t load_unit_tac_sprint_ini(uint32_t humanId) {
    if (g_iniPath[0] == L'\0' || humanId == 0) return -1;
    wchar_t key[32];
    swprintf(key, 32, L"unit_%u", humanId);
    int v = (int)GetPrivateProfileIntW(L"TacSprint", key, -1, g_iniPath);
    if (v < -1 || v > 1) return -1;
    return (int32_t)v;
}

static void save_unit_tac_sprint_ini(uint32_t humanId, int32_t mode) {
    if (g_iniPath[0] == L'\0' || humanId == 0) return;
    wchar_t key[32];
    swprintf(key, 32, L"unit_%u", humanId);
    if (mode < 0) {
        WritePrivateProfileStringW(L"TacSprint", key, NULL, g_iniPath);
    } else {
        WritePrivateProfileStringW(L"TacSprint", key, mode ? L"1" : L"0", g_iniPath);
    }
}

static int32_t load_unit_melee_style_ini(uint32_t humanId) {
    if (g_iniPath[0] == L'\0' || humanId == 0) return -1;
    wchar_t key[32];
    swprintf(key, 32, L"unit_%u", humanId);
    int v = (int)GetPrivateProfileIntW(L"MeleeStyle", key, -1, g_iniPath);
    if (v < -1 || v > 1) return -1;
    return (int32_t)v;
}

static void save_unit_melee_style_ini(uint32_t humanId, int32_t mode) {
    if (g_iniPath[0] == L'\0' || humanId == 0) return;
    wchar_t key[32];
    swprintf(key, 32, L"unit_%u", humanId);
    if (mode < 0) {
        WritePrivateProfileStringW(L"MeleeStyle", key, NULL, g_iniPath);
    } else {
        WritePrivateProfileStringW(L"MeleeStyle", key, mode ? L"1" : L"0", g_iniPath);
    }
}

static int32_t load_unit_cant_aim_ini(uint32_t humanId) {
    if (g_iniPath[0] == L'\0' || humanId == 0) return CANT_INHERIT;
    wchar_t key[32];
    swprintf(key, 32, L"unit_%u", humanId);
    int v = (int)GetPrivateProfileIntW(L"CantAim", key, CANT_INHERIT, g_iniPath);
    if (v < CANT_INHERIT || v > CANT_ON) return CANT_INHERIT;
    return (int32_t)v;
}

static void save_unit_cant_aim_ini(uint32_t humanId, int32_t mode) {
    if (g_iniPath[0] == L'\0' || humanId == 0) return;
    wchar_t key[32];
    swprintf(key, 32, L"unit_%u", humanId);
    if (mode == CANT_INHERIT) {
        WritePrivateProfileStringW(L"CantAim", key, NULL, g_iniPath);
    } else {
        wchar_t val[16];
        swprintf(val, 16, L"%d", (int)mode);
        WritePrivateProfileStringW(L"CantAim", key, val, g_iniPath);
    }
}

static int32_t load_unit_stance_ini(uint32_t humanId) {
    if (g_iniPath[0] == L'\0' || humanId == 0) return STANCE_INHERIT;
    wchar_t key[32];
    swprintf(key, 32, L"unit_%u", humanId);
    int v = (int)GetPrivateProfileIntW(L"Units", key, STANCE_INHERIT, g_iniPath);
    if (v < STANCE_INHERIT || v > STANCE_LOW_READY) return STANCE_INHERIT;
    return (int32_t)v;
}

static void save_unit_stance_ini(uint32_t humanId, int32_t stance) {
    if (g_iniPath[0] == L'\0' || humanId == 0) return;
    wchar_t key[32];
    swprintf(key, 32, L"unit_%u", humanId);
    if (stance == STANCE_INHERIT) {
        WritePrivateProfileStringW(L"Units", key, NULL, g_iniPath);
    } else {
        wchar_t val[16];
        swprintf(val, 16, L"%d", (int)stance);
        WritePrivateProfileStringW(L"Units", key, val, g_iniPath);
    }
}

/* --- Animation library lookup --- */

static const char* get_anim_info_name(const void* animInfo) {
    if (!animInfo || g_offAnimInfoName < 0 || g_offHashedStrPtr < 0) return NULL;
    const uint8_t* p = (const uint8_t*)animInfo + g_offAnimInfoName + g_offHashedStrPtr;
    return *(const char* const*)p;
}

static float get_active_anim_speed(void) {
    if (g_playHasData && g_api && g_api->IsReplaying && g_api->IsReplaying() != 0) {
        return clamp_anim_speed((float)g_playHeader.animSpeedPct / 100.0f);
    }
    return clamp_anim_speed(g_optAnimSpeed);
}

static void apply_anim_speed_to_clips(void) {
    float spd = get_active_anim_speed();
    g_appliedAnimSpeed = spd;
    if (g_offAnimInfoSpeed >= 0) {
        /* Only speed-scale stance/transition/sprint clips; keep melee strikes 1.0x so Event frame="7" stays synced to meleeActionTimeMsec */
        for (int c = 0; c < CLIP_SPEED_SCALED_COUNT; ++c) {
            if (!g_clips[c]) continue;
            uint8_t* info = (uint8_t*)g_clips[c];
            float baseSpd = g_clipBaseSpeed[c];
            if (fabsf(baseSpd) < 0.01f) baseSpd = 1.0f;
            *(float*)(info + g_offAnimInfoSpeed) = baseSpd * spd;
            if (g_offAnimInfoMoveSpeed >= 0 && g_clipBaseMoveSpeed[c] > 0.01f) {
                *(float*)(info + g_offAnimInfoMoveSpeed) = g_clipBaseMoveSpeed[c] / spd;
            }
        }
    }

    /* Also update fSpeed live on any currently-running hr_* clips on friendly units */
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gc || g_offEntityAnimMgr < 0 || g_offAnimMgrRunning < 0 ||
        g_offRunListData < 0 || g_offRunListCount < 0 ||
        g_offRunAnimName < 0 || g_offRunAnimSpeed < 0 || g_offStaticStrBuf < 0) {
        return;
    }
    for (int i = 0; i < g_unitCount; ++i) {
        void* h = pool_lookup_human(gc, g_units[i].entityId);
        if (!h) continue;
        const void* mgr = *(const void* const*)((const uint8_t*)h + g_offEntityAnimMgr);
        if (!mgr) continue;
        const uint8_t* listPtr = (const uint8_t*)mgr + g_offAnimMgrRunning;
        int32_t count = *(const int32_t*)(listPtr + g_offRunListCount);
        if (count <= 0 || count > 32) continue;
        void* const* items = *(void* const* const*)(listPtr + g_offRunListData);
        if (!items) continue;
        for (int k = 0; k < count; ++k) {
            if (!items[k]) continue;
            const char* rname = (const char*)((const uint8_t*)items[k] + g_offRunAnimName + g_offStaticStrBuf);
            if (!rname || strncmp(rname, "hr_", 3) != 0) continue;
            for (int c = 0; c < CLIP_SPEED_SCALED_COUNT; ++c) {
                if (strcmp(rname, kClipNames[c]) == 0) {
                    float baseSpd = g_clipBaseSpeed[c];
                    if (fabsf(baseSpd) < 0.01f) baseSpd = 1.0f;
                    *(float*)((uint8_t*)items[k] + g_offRunAnimSpeed) = baseSpd * spd;
                    break;
                }
            }
        }
    }
}

static void resolve_custom_clips(void) {
    if (g_clipsResolved) return;
    if (!g_pAnimLibrary || g_offAnimLibList < 0 || g_offAnimListData < 0 || g_offAnimListCount < 0 || g_sizeAnimInfo == 0) {
        return;
    }

    const uint8_t* listPtr = (const uint8_t*)g_pAnimLibrary + g_offAnimLibList;
    uint8_t* data = *(uint8_t* const*)(listPtr + g_offAnimListData);
    int32_t count = *(const int32_t*)(listPtr + g_offAnimListCount);
    if (!data || count <= 0 || count > 65536) return;

    int found = 0;
    for (int32_t i = 0; i < count; ++i) {
        void* info = data + (size_t)i * (size_t)g_sizeAnimInfo;
        const char* name = get_anim_info_name(info);
        if (!name || !name[0]) continue;
        if (name[0] != 'h' || name[1] != 'r' || name[2] != '_') continue;
        for (int c = 0; c < CLIP_COUNT; ++c) {
            if (!g_clips[c] && strcmp(name, kClipNames[c]) == 0) {
                g_clips[c] = info;
                g_clipBaseSpeed[c] = (g_offAnimInfoSpeed >= 0) ? *(const float*)((const uint8_t*)info + g_offAnimInfoSpeed) : 1.0f;
                g_clipBaseMoveSpeed[c] = (g_offAnimInfoMoveSpeed >= 0) ? *(const float*)((const uint8_t*)info + g_offAnimInfoMoveSpeed) : 0.0f;
                ++found;
                break;
            }
        }
    }

    if (found == CLIP_COUNT) {
        g_clipsResolved = true;
        apply_anim_speed_to_clips();
        g_api->Log("Resolved all %d/%d custom Ready Up animation clips (speed=%.2fx).", found, CLIP_COUNT, g_optAnimSpeed);
    } else if (found > 0) {
        g_clipsResolved = true;
        apply_anim_speed_to_clips();
        g_api->Log("WARN: Resolved only %d/%d custom Ready Up animation clips.", found, CLIP_COUNT);
    }
}

/* --- Friendly unit & replay helpers --- */

static bool is_replay_active(void) {
    /* Strictly use official dk2ml API v3 IsReplaying() (GameClient::CGAMEFLAG_REPLAYING).
     * Never fall back to m_replayControls.duration, which can remain > 0 during normal missions! */
    return (g_api && g_api->IsReplaying && g_api->IsReplaying() != 0);
}

static int32_t get_game_time_ms(void) {
    if (g_offGameCommonTime < 0) return 0;
    if (!is_replay_active()) {
        void* gs = g_ppGameServer ? *g_ppGameServer : NULL;
        if (gs) return *(const int32_t*)((const uint8_t*)gs + g_offGameCommonTime);
    }
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (gc) return *(const int32_t*)((const uint8_t*)gc + g_offGameCommonTime);
    return 0;
}

static bool replay_header_master_enabled(void) {
    return (g_playHeader.masterEnabled & 0x01u) != 0u;
}

static bool replay_header_depressed_low_ready(void) {
    if ((g_playHeader.masterEnabled & 0x02u) == 0u) return false; /* legacy v2 replay */
    return (g_playHeader.masterEnabled & 0x04u) != 0u;
}

static bool replay_lookup_state(uint32_t entityId, int32_t timeMs,
                                int32_t* outPri, int32_t* outPis, bool* outKr, bool* outTs, uint8_t* outOvr,
                                int32_t* outMs, int32_t* outMeleeFlags,
                                bool* outDepressedLr, bool* outAimingAtTarget,
                                bool* outFlaggingTeammate, bool* outCantActive) {
    if (!g_playHasData) return false;
    int32_t pri = (int32_t)g_playHeader.globalPrimary;
    int32_t pis = (int32_t)g_playHeader.globalPistol;
    bool    kr  = (g_playHeader.globalKeepReady != 0);
    bool    ts  = (g_playHeader.globalTacSprint != 0);
    uint8_t ovr = EQP_OVR_NONE;
    int32_t ms  = (g_playHeader.globalMeleeStyle == 1) ? MELEE_STYLE_VANILLA
                : (g_playHeader.globalMeleeStyle == 2) ? MELEE_STYLE_MUZZLE_STRIKE
                : (int32_t)g_optMeleeStyle;
    int32_t mfl = -1; /* -1 = not explicitly latched in replay; else raw meleeFlags bitmask */
    bool    dlr = replay_header_depressed_low_ready();
    bool    aim = false;
    bool    flg = false;
    bool    cnt = false;
    if (!replay_header_master_enabled()) {
        pri = STANCE_LOW_PORT;
        pis = PISTOL_LOW_PORT;
        kr  = false;
        ts  = false;
        ovr = EQP_OVR_NONE;
        ms  = MELEE_STYLE_VANILLA;
        dlr = false;
        aim = false;
        flg = false;
        cnt = false;
    } else {
        for (uint32_t i = 0; i < g_playCount; ++i) {
            if (g_playEvents[i].timeMs > timeMs) break; /* chronologically sorted */
            if (g_playEvents[i].entityId != entityId) continue;
            pri = (int32_t)g_playEvents[i].priStance;
            pis = (int32_t)g_playEvents[i].pisStance;
            kr  = (g_playEvents[i].keepReady != 0);
            ts  = (g_playEvents[i].tacSprint != 0);
            ovr = g_playEvents[i].eqpOvr;
            if (g_playEvents[i].meleeStyle == 1) ms = MELEE_STYLE_VANILLA;
            else if (g_playEvents[i].meleeStyle == 2) ms = MELEE_STYLE_MUZZLE_STRIKE;
            if ((g_playEvents[i].meleeFlags & 0x01u) != 0u) {
                mfl = (int32_t)g_playEvents[i].meleeFlags;
            }
            if ((g_playEvents[i].aimFlags & 0x01u) != 0u) {
                dlr = ((g_playEvents[i].aimFlags & 0x02u) != 0u);
                aim = ((g_playEvents[i].aimFlags & 0x04u) != 0u);
                flg = ((g_playEvents[i].aimFlags & 0x08u) != 0u);
                cnt = ((g_playEvents[i].aimFlags & 0x10u) != 0u);
            }
        }
    }
    if (outPri) *outPri = pri;
    if (outPis) *outPis = pis;
    if (outKr)  *outKr  = kr;
    if (outTs)  *outTs  = ts;
    if (outOvr) *outOvr = ovr;
    if (outMs)  *outMs  = ms;
    if (outMeleeFlags)       *outMeleeFlags       = mfl;
    if (outDepressedLr)      *outDepressedLr      = dlr;
    if (outAimingAtTarget)   *outAimingAtTarget   = aim;
    if (outFlaggingTeammate) *outFlaggingTeammate = flg;
    if (outCantActive)       *outCantActive       = cnt;
    return true;
}

static bool is_goodguy_template(const void* human) {
    if (!human || !g_goodGuyReady) return false;
    const void* tmpl = *(const void* const*)((const uint8_t*)human + g_offEntityTemplate);
    if (!tmpl) return false;
    int32_t hType = *(const int32_t*)((const uint8_t*)tmpl + g_offHumanTmplType);
    return (int64_t)hType == g_humanGoodGuy;
}

static bool is_friendly_human(const void* human) {
    if (!human) return false;
    if (g_offHumanMountedId >= 0) {
        uint32_t mounted = *(const uint32_t*)((const uint8_t*)human + g_offHumanMountedId);
        if (mounted != 0) return false;
    }
    /* In Replays, m_isControlable and m_ownerMask are 0; Human_Template::type == HUMAN_GOODGUY
     * reliably identifies friendly operators in live missions, Co-op, AND Replays (excludes
     * HUMAN_BADGUY, HUMAN_HOSTAGE, HUMAN_CIVILIAN, and HUMAN_RESCUED). */
    if (g_goodGuyReady) {
        return is_goodguy_template(human);
    }
    uint32_t ownerMask = *(const uint32_t*)((const uint8_t*)human + g_offHumanOwnerMask);
    uint8_t controlable = *(const uint8_t*)((const uint8_t*)human + g_offHumanControlable);
    return (ownerMask != 0 && controlable != 0);
}

static bool is_human_alive(const void* human) {
    if (!human || g_offEntityHealth < 0) return false;
    float hp = *(const float*)((const uint8_t*)human + g_offEntityHealth);
    return hp > 0.0f;
}

static void lookup_team_name_from_roster(const char* unitName, char* outTeam, size_t outSz) {
    if (!outTeam || outSz == 0) return;
    outTeam[0] = '\0';
    if (!g_rosterReady || !unitName || !unitName[0] || !g_pRosterSquads) return;

    const uint8_t* list = (const uint8_t*)g_pRosterSquads;
    void* const* squads = *(void* const* const*)(list + g_offListSquadData);
    int32_t numSquads   = *(const int32_t*)(list + g_offListSquadCount);
    if (!squads || numSquads <= 0 || numSquads > 256) return;

    for (int32_t s = 0; s < numSquads; ++s) {
        const uint8_t* sq = (const uint8_t*)squads[s];
        if (!sq) continue;
        int32_t numT = *(const int32_t*)(sq + g_offSquadNumRoster);
        if (numT <= 0 || numT > 128) continue;
        const uint8_t* rosterBase = sq + g_offSquadRoster;
        for (int32_t t = 0; t < numT; ++t) {
            const uint8_t* trp = rosterBase + (size_t)t * g_szRosterTrooper;
            const char* tName = (const char*)(trp + g_offTrooperId + g_offHumanIdName + g_offStaticStrBuf);
            if (tName && tName[0] && strcmp(tName, unitName) == 0) {
                const char* sqName = (const char*)(sq + g_offSquadName + g_offStaticStr32Buf);
                if (sqName && sqName[0]) {
                    snprintf(outTeam, outSz, "%.31s", sqName);
                }
                return;
            }
        }
    }
}

static void resolve_unit_identity(TrackedUnit* u, const void* human) {
    if (!u || !human || g_offHumanId < 0 || g_offHumanIdName < 0 || g_offStaticStrBuf < 0) return;
    const uint8_t* nameStr = (const uint8_t*)human + g_offHumanId + g_offHumanIdName;
    const char* rawName = (const char*)(nameStr + g_offStaticStrBuf);
    if (!rawName || !rawName[0]) return;

    /* Re-check rawName against u->unitName so placeholder -> real trooper swaps
     * (e.g. "bv_operator_5" -> "SPOCK" / "SKIPPY") update immediately without
     * re-scanning Roster::m_squads when the name hasn't changed! */
    bool nameChanged = (!u->nameResolved || strcmp(rawName, u->unitName) != 0);
    if (!nameChanged) return;

    snprintf(u->unitName, sizeof(u->unitName), "%.47s", rawName);
    lookup_team_name_from_roster(u->unitName, u->teamName, sizeof(u->teamName));

    uint32_t nameHash = (g_offStaticStrHash >= 0) ? *(const uint32_t*)(nameStr + g_offStaticStrHash) : 0;
    if (nameHash == 0) {
        /* FNV-1a fallback hash of unit name */
        uint32_t h = 2166136261u;
        for (const char* p = u->unitName; *p; ++p) {
            h ^= (uint8_t)(*p);
            h *= 16777619u;
        }
        nameHash = h ? h : u->entityId;
    }

    if (u->humanId != nameHash || !u->nameResolved) {
        u->humanId        = nameHash;
        u->stance         = load_unit_stance_ini(u->humanId);
        u->tacSprintMode  = load_unit_tac_sprint_ini(u->humanId);
        u->meleeStyleMode = load_unit_melee_style_ini(u->humanId);
        u->cantAimMode    = load_unit_cant_aim_ini(u->humanId);
        u->nameResolved   = true;
    }
}

static TrackedUnit* find_or_track_unit(const void* human) {
    if (!human || !is_friendly_human(human)) return NULL;
    uint32_t eid = *(const uint32_t*)((const uint8_t*)human + g_offEntityId);
    if (eid == 0 || eid >= ENTITY_POOL_CAP) return NULL;

    for (int i = 0; i < g_unitCount; ++i) {
        if (g_units[i].entityId == eid) {
            return &g_units[i];
        }
    }
    if (g_unitCount >= MAX_TRACKED_UNITS) return NULL;

    TrackedUnit* u = &g_units[g_unitCount++];
    memset(u, 0, sizeof(*u));
    u->entityId          = eid;
    u->humanId           = eid;
    u->stance            = STANCE_INHERIT;
    u->keepReadyMode     = -1;
    u->tacSprintMode     = -1;
    u->meleeStyleMode    = -1;
    u->cantAimMode       = CANT_INHERIT;
    u->meleePriStance    = -1;
    u->prevOrigEqpState  = -1;
    u->lastSentPrimary     = -99;
    u->lastSentPistol      = -99;
    u->lastSentKeepReady   = -99;
    u->lastSentTacSprint   = -99;
    u->lastSentMeleeStyle  = -99;
    u->lastSentDepressedLr = -99;
    u->lastSentTeammateHr   = -99;
    u->lastSentCantMode     = -99;
    u->lastSentCantPriority = -99;
    u->lastRecPri          = -99;
    u->lastRecPis          = -99;
    u->lastRecKr           = -99;
    u->lastRecTs           = -99;
    u->lastRecOvr          = -99;
    u->lastRecMs           = -99;
    u->lastRecMf           = -99;
    u->lastRecAimFlags     = -99;
    u->lastPlayPri         = -99;
    u->lastPlayPis         = -99;
    u->lastPlayKr          = -99;
    u->lastPlayTs          = -99;
    u->lastPlayOvr         = -99;
    u->lastPlayAimFlags    = -99;
    resolve_unit_identity(u, human);
    if (!u->nameResolved) {
        u->stance         = load_unit_stance_ini(u->humanId);
        u->keepReadyMode  = -1;
        u->tacSprintMode  = load_unit_tac_sprint_ini(u->humanId);
        u->meleeStyleMode = load_unit_melee_style_ini(u->humanId);
        u->cantAimMode    = load_unit_cant_aim_ini(u->humanId);
    }
    return u;
}

static const char* unit_display_name(const TrackedUnit* u, char* fallbackBuf, size_t fallbackSz) {
    if (u && u->unitName[0] != '\0') return u->unitName;
    snprintf(fallbackBuf, fallbackSz, "Unit #%u", u ? u->entityId : 0u);
    return fallbackBuf;
}

/* --- Co-op helpers --- */

static bool coop_is_multiplayer(void) {
    if (!g_coopSyncReady || is_replay_active()) return false;
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gc || g_offGameClientServer < 0 || g_offGcServerState < 0) return false;
    void* gs = g_ppGameServer ? *g_ppGameServer : NULL;
    if (gs) {
        if (g_offGameServerClients < 0 || g_offServerClientState < 0 || g_szServerClient == 0) return false;
        const uint8_t* clients = (const uint8_t*)gs + g_offGameServerClients;
        int connected = 0;
        for (int i = 0; i < 4; ++i) {
            int32_t st = *(const int32_t*)(clients + (size_t)i * g_szServerClient + g_offServerClientState);
            if (st >= 2) connected++;
        }
        return connected > 1;
    }
    int32_t gcSrvState = *(const int32_t*)((const uint8_t*)gc + g_offGameClientServer + g_offGcServerState);
    return gcSrvState >= 2;
}

static bool can_local_control(const void* human) {
    if (!human) return false;
    if (!coop_is_multiplayer() || !g_fnCanLocalClientControl) return true;
    return g_fnCanLocalClientControl(human);
}

static void coop_queue_msg(const char* msg) {
    if (!msg || !msg[0] || !coop_is_multiplayer()) return;
    int nextTail = (g_coopOutTail + 1) % COOP_OUT_CAP;
    if (nextTail == g_coopOutHead) {
        g_coopOutHead = (g_coopOutHead + 1) % COOP_OUT_CAP;
    }
    strncpy(g_coopOut[g_coopOutTail], msg, COOP_MSG_LEN - 1);
    g_coopOut[g_coopOutTail][COOP_MSG_LEN - 1] = '\0';
    g_coopOutTail = nextTail;
}

static void coop_tick_send(void) {
    if (!g_fnNetSendChatMessage || !coop_is_multiplayer()) {
        g_coopOutHead = g_coopOutTail = 0;
        return;
    }
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gc) return;
    uint32_t now = GetTickCount();
    int sent = 0;
    while (g_coopOutHead != g_coopOutTail && sent < 4) {
        if (sent > 0 && (now - g_coopLastSendTick) < 15u) break;
        g_fnNetSendChatMessage(gc, g_coopOut[g_coopOutHead]);
        g_coopOutHead = (g_coopOutHead + 1) % COOP_OUT_CAP;
        g_coopLastSendTick = now;
        sent++;
    }
}

static void scan_friendly_units_from_pool(void* gameClient) {
    if (!gameClient || g_offEntityPool < 0 || !g_ppHumanClientType || !*g_ppHumanClientType) return;
    void* expectedType = *g_ppHumanClientType;
    void** pool = (void**)((uint8_t*)gameClient + g_offEntityPool);

    /* Remove stale entries and refresh identities of live friendly Human_Client */
    int writeIdx = 0;
    for (int i = 0; i < g_unitCount; ++i) {
        void* h = pool_lookup_human(gameClient, g_units[i].entityId);
        if (h && is_friendly_human(h)) {
            resolve_unit_identity(&g_units[i], h);
            if (writeIdx != i) g_units[writeIdx] = g_units[i];
            ++writeIdx;
        }
    }
    g_unitCount = writeIdx;

    /* Discover any friendly Human_Client in the entity pool (even before its first SetPrimaryAnimation) */
    for (uint32_t id = 1; id < ENTITY_POOL_CAP; ++id) {
        void* ent = pool[id];
        if (!ent) continue;
        if (entity_get_type(ent) != expectedType) continue;
        if (!is_friendly_human(ent)) continue;
        find_or_track_unit(ent);
    }
}

static bool is_keep_ready_active_for_human(const void* human, const TrackedUnit* u) {
    if (u && is_replay_active() && g_playHasData) {
        bool kr = false;
        replay_lookup_state(u->entityId, get_game_time_ms(), NULL, NULL, &kr, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        return kr;
    }
    if (u && coop_is_multiplayer() && !can_local_control(human)) {
        return u->isRemoteSynced ? u->remoteKeepReady : false;
    }
    if (!g_optMasterEnabled) return false;
    if (u && u->keepReadyMode >= 0) return u->keepReadyMode != 0;
    return g_optKeepReadyGlob;
}

static bool is_keep_ready_active(const TrackedUnit* u) {
    if (!g_optMasterEnabled) return false;
    if (u && u->keepReadyMode >= 0) return u->keepReadyMode != 0;
    return g_optKeepReadyGlob;
}

static bool is_tac_sprint_active_for_human(const void* human) {
    TrackedUnit* u = find_or_track_unit(human);
    if (u && is_replay_active() && g_playHasData) {
        bool ts = false;
        replay_lookup_state(u->entityId, get_game_time_ms(), NULL, NULL, NULL, &ts, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        return ts;
    }
    if (u && coop_is_multiplayer() && !can_local_control(human)) {
        return u->isRemoteSynced ? u->remoteTacSprint : false;
    }
    if (!g_optMasterEnabled) return false;
    if (u && u->tacSprintMode >= 0) return u->tacSprintMode != 0;
    return g_optTacSprintGlob;
}

static bool is_depressed_low_ready_active_for_human(const void* human) {
    TrackedUnit* u = find_or_track_unit(human);
    if (u && is_replay_active() && g_playHasData) {
        bool dlr = false;
        replay_lookup_state(u->entityId, get_game_time_ms(), NULL, NULL, NULL, NULL, NULL, NULL, NULL, &dlr, NULL, NULL, NULL);
        return dlr;
    }
    if (u && coop_is_multiplayer() && !can_local_control(human)) {
        return u->isRemoteSynced ? u->remoteDepressedLr : false;
    }
    return g_optMasterEnabled && g_optDepressedLowReady;
}

static bool is_teammate_high_ready_active_for_human(const void* human) {
    TrackedUnit* u = find_or_track_unit(human);
    if (u && coop_is_multiplayer() && !can_local_control(human)) {
        return u->isRemoteSynced ? u->remoteTeammateHr : false;
    }
    return g_optMasterEnabled && g_optTeammateHighReady;
}

static bool is_human_actively_aiming_at_target(const void* human) {
    TrackedUnit* u = find_or_track_unit(human);
    if (!u) return false;
    if (is_replay_active() && g_playHasData) {
        bool aim = false;
        replay_lookup_state(u->entityId, get_game_time_ms(), NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &aim, NULL, NULL);
        return aim;
    }
    return u->isAimingAtTarget;
}

static bool is_human_flagging_teammate_now(const void* human) {
    TrackedUnit* u = find_or_track_unit(human);
    if (!u) return false;
    if (is_replay_active() && g_playHasData) {
        bool flg = false;
        replay_lookup_state(u->entityId, get_game_time_ms(), NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &flg, NULL);
        return flg;
    }
    return u->flaggingTeammate;
}

static bool is_human_using_nvg_or_dark(const void* human) {
    if (!human) return false;
    bool hasNvg = false;
    if (g_offHumanHasNvg >= 0 && *(const uint8_t*)((const uint8_t*)human + g_offHumanHasNvg) != 0) {
        hasNvg = true;
    }
    if (g_offHumanHasPermNvg >= 0 && *(const uint8_t*)((const uint8_t*)human + g_offHumanHasPermNvg) != 0) {
        hasNvg = true;
    }
    if (!hasNvg) return false;

    bool inDark = (g_offHumanInDarkness >= 0 &&
                   *(const uint8_t*)((const uint8_t*)human + g_offHumanInDarkness) != 0);
    bool nvgViewOn = false;
    if (g_ppRenderer && *g_ppRenderer && g_offRendererRenderOptions >= 0 && g_offRenderOptionsNvg >= 0) {
        const uint8_t* ren = (const uint8_t*)(*g_ppRenderer);
        nvgViewOn = (*(const uint8_t*)(ren + g_offRendererRenderOptions + g_offRenderOptionsNvg) != 0);
    }

    switch (g_optCantAutoTrigger) {
        case 1:  return nvgViewOn;               /* NVG View Only */
        case 2:  return inDark && !nvgViewOn;    /* Night (NVG View Off) */
        case 3:  return true;                    /* Anytime NVG Equipped */
        case 4:  return false;                   /* Off */
        default: return inDark || nvgViewOn;     /* NVG + Night or NVG View */
    }
}

static int32_t get_effective_cant_mode_local(const TrackedUnit* u) {
    if (!g_optMasterEnabled) return CANT_OFF;
    if (u && u->cantAimMode != CANT_INHERIT) return u->cantAimMode;
    return (int32_t)g_optGlobalCantMode;
}

static bool is_canted_aim_active_for_human(const void* human) {
    if (!human) return false;
    TrackedUnit* u = find_or_track_unit(human);
    if (u && is_replay_active() && g_playHasData) {
        bool cnt = false;
        replay_lookup_state(u->entityId, get_game_time_ms(), NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &cnt);
        return cnt;
    }
    int32_t mode = CANT_OFF;
    if (u && coop_is_multiplayer() && !can_local_control(human)) {
        mode = u->isRemoteSynced ? u->remoteCantMode : CANT_OFF;
    } else {
        mode = get_effective_cant_mode_local(u);
    }
    if (mode == CANT_ON)   return true;
    if (mode == CANT_AUTO) return is_human_using_nvg_or_dark(human);
    return false;
}

static bool is_tac_sprint_active_local(const TrackedUnit* u) {
    if (!g_optMasterEnabled) return false;
    if (u && u->tacSprintMode >= 0) return u->tacSprintMode != 0;
    return g_optTacSprintGlob;
}

static bool replay_lookup_undercover(uint32_t entityId, int32_t timeMs, bool* outHasBit) {
    if (outHasBit) *outHasBit = false;
    if (!g_playHasData || !replay_header_master_enabled()) return false;
    bool hasBit = false;
    bool uc = false;
    for (uint32_t i = 0; i < g_playCount; ++i) {
        if (g_playEvents[i].timeMs > timeMs) break;
        if (g_playEvents[i].entityId != entityId) continue;
        if ((g_playEvents[i].aimFlags & 0x40u) != 0u) {
            hasBit = true;
            uc = ((g_playEvents[i].aimFlags & 0x20u) != 0u);
        }
    }
    if (outHasBit) *outHasBit = hasBit;
    return uc;
}

static bool is_human_equipped_firearm(const void* human);
static bool is_human_using_pistol_animset(const void* human);
static const char* get_primary_running_anim_name(const void* human);

static bool is_human_undercover(const void* human) {
    if (!human) return false;
    /* Authoritative server concealment check (Singleplayer & Co-op Host) */
    if (!is_replay_active() && g_fnCurrentConcealment && g_offEntityId >= 0) {
        uint32_t eid = *(const uint32_t*)((const uint8_t*)human + g_offEntityId);
        void* hs = pool_lookup_human_server(eid);
        if (hs) {
            return g_fnCurrentConcealment(hs) > 0;
        }
    }
    /* Replay authoritative bit (if recorded) */
    if (is_replay_active() && g_playHasData && g_offEntityId >= 0) {
        uint32_t eid = *(const uint32_t*)((const uint8_t*)human + g_offEntityId);
        bool hasBit = false;
        bool uc = replay_lookup_undercover(eid, get_game_time_ms(), &hasBit);
        if (hasBit) return uc;
    }
    /* Client / Legacy Replay / Co-op Guest fallback:
     * BaseConcealment() ignores negative concealment modifiers from rifles/helmets/armor,
     * which caused overt Blue Vector / DEVGRU riflemen to look undercover in Replays!
     * Any operator holding an overt rifle (not unarmed/covert/concealed) is NEVER undercover. */
    if (is_human_equipped_firearm(human) && !is_human_using_pistol_animset(human)) {
        const char* cur = get_primary_running_anim_name(human);
        if (!cur || (strstr(cur, "weaponless") == NULL &&
                     strstr(cur, "unarmed") == NULL &&
                     strstr(cur, "covert") == NULL &&
                     strstr(cur, "conceal") == NULL)) {
            return false;
        }
    }
    if (g_fnBaseConcealment) {
        if (g_fnBaseConcealment(human) <= 0) return false;
        if (g_offHumanSuspicion >= 0) {
            float susp = *(const float*)((const uint8_t*)human + g_offHumanSuspicion);
            if (susp >= 0.99f) return false;
        }
        return true;
    }
    return false;
}

static bool is_dwc_active_for_human(const void* human) {
    if (!human || !g_api || !g_api->GetInterface) return false;
    const DWC_IndicatorState_V1* iface = (const DWC_IndicatorState_V1*)g_api->GetInterface("DWC.IndicatorState", 1u, NULL);
    if (iface && iface->structSize >= sizeof(DWC_IndicatorState_V1) && iface->IsBadgeActiveForHuman) {
        return iface->IsBadgeActiveForHuman(human);
    }
    return false;
}

static bool is_server_human_in_contact(uint32_t entityId) {
    if (g_offHumanServerBrain < 0 || g_offBrainCurrentTarget < 0) return false;
    void* hs = pool_lookup_human_server(entityId);
    if (!hs) return false;
    void* brain = *(void**)((uint8_t*)hs + g_offHumanServerBrain);
    if (!brain) return false;
    uint32_t curTarget = *(const uint32_t*)((const uint8_t*)brain + g_offBrainCurrentTarget);
    return curTarget != 0;
}

static bool is_barrel_blocked_by_wall(const void* human, const uint8_t* state, uint32_t entityId) {
    if (!human || !state || !g_optWallAutoFold) return false;
    if (g_offStateLosBlocker >= 0) {
        uint32_t blocker = *(const uint32_t*)(state + g_offStateLosBlocker);
        if (blocker != 0) return true;
    }
    if (!g_raycastReady || g_offEntityOrigin < 0 || g_offStateAimDir < 0) {
        return false;
    }
    /* Prefer GameClient's CollisionWorld so wall-barrel auto-fold works identically on Co-op Guests and Host! */
    void* colWorld = NULL;
    if (g_ppGameClient && *g_ppGameClient) {
        colWorld = *(void**)((uint8_t*)(*g_ppGameClient) + g_offGameCommonColWorld);
    }
    if (!colWorld && g_ppGameServer && *g_ppGameServer) {
        colWorld = *(void**)((uint8_t*)(*g_ppGameServer) + g_offGameCommonColWorld);
    }
    if (!colWorld) return false;

    const Vec3* org = (const Vec3*)((const uint8_t*)human + g_offEntityOrigin);
    const Vec3* aim = (const Vec3*)(state + g_offStateAimDir);
    float len = sqrtf(aim->x * aim->x + aim->z * aim->z);
    if (len < 0.01f) return false;

    Vec3 rayOrg = { org->x, org->y + 1.35f, org->z };
    Vec3 rayDir = { aim->x / len, 0.0f, aim->z / len };

    uint8_t params[RAYCAST_BUF_MAX];
    uint8_t result[RAYCAST_BUF_MAX];
    memset(params, 0, sizeof(params));
    memset(result, 0, sizeof(result));

    *(Vec3*)(params + g_offRayParamsOrigin)     = rayOrg;
    *(Vec3*)(params + g_offRayParamsDir)        = rayDir;
    *(float*)(params + g_offRayParamsDist)      = clamp_f(g_optWallFoldDist, WALL_FOLD_MIN_DIST, WALL_FOLD_MAX_DIST);
    *(uint32_t*)(params + g_offRayParamsFlags)  = (uint32_t)g_colVisionBlock;
    *(uint32_t*)(params + g_offRayParamsIgnore) = entityId;

    if (!g_fnRaycastClosestHit(colWorld, params, result)) return false;
    return (*(const uint8_t*)(result + g_offRayResultBlocking) != 0);
}

/* Returns true if a standing, living friendly teammate is inside our muzzle lane
 * with clear line-of-sight (no blocking wall between us). Uses spatial hysteresis
 * so teammates crossing lane edges never cause animation flutter.
 * Works identically on SP, Co-op Host, and Co-op Guest, and harmonizes with
 * Rake5000's Realistic Gameplay Overhaul / Friendly Fire Prevention. */
static bool is_flagging_teammate_dir(const void* human, uint32_t entityId, const Vec3* aimDir, bool currentlyFlagging) {
    if (!human || !aimDir || g_offEntityOrigin < 0) return false;
    if (!is_teammate_high_ready_active_for_human(human)) return false;

    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gc) return false;

    float aimLen = sqrtf(aimDir->x * aimDir->x + aimDir->z * aimDir->z);
    if (aimLen < 0.01f) return false;
    float ax = aimDir->x / aimLen;
    float az = aimDir->z / aimLen;

    const Vec3* myOrg = (const Vec3*)((const uint8_t*)human + g_offEntityOrigin);
    float enterRange = clamp_f(g_optTeammateRange, TEAMMATE_RANGE_MIN, TEAMMATE_RANGE_MAX);
    float maxFwd = currentlyFlagging ? (enterRange + 0.50f) : enterRange;
    float minFwd = currentlyFlagging ? 0.15f : TEAMMATE_FLAG_MIN_FWD;
    float maxLat = currentlyFlagging ? TEAMMATE_FLAG_EXIT_LAT : TEAMMATE_FLAG_ENTER_LAT;

    void* colWorld = NULL;
    if (g_raycastReady) {
        colWorld = *(void**)((uint8_t*)gc + g_offGameCommonColWorld);
        if (!colWorld && g_ppGameServer && *g_ppGameServer) {
            colWorld = *(void**)((uint8_t*)(*g_ppGameServer) + g_offGameCommonColWorld);
        }
    }

    for (int i = 0; i < g_unitCount; ++i) {
        const TrackedUnit* otherU = &g_units[i];
        if (otherU->entityId == entityId) continue;
        /* Optionally allow standing troopers to aim over a crouched point man */
        if (g_optIgnoreCrouchedTm && otherU->isCrouched) continue;

        void* other = pool_lookup_human(gc, otherU->entityId);
        if (!other || !is_friendly_human(other) || !is_human_alive(other)) continue;

        const Vec3* oOrg = (const Vec3*)((const uint8_t*)other + g_offEntityOrigin);
        float dy = fabsf(oOrg->y - myOrg->y);
        if (dy > 1.20f) continue;

        float dx = oOrg->x - myOrg->x;
        float dz = oOrg->z - myOrg->z;
        float fwd = dx * ax + dz * az;
        if (fwd < minFwd || fwd > maxFwd) continue;

        float lat = fabsf(dx * az - dz * ax);
        if (lat > maxLat) continue;

        /* Skip if solid cover / wall separates us from this teammate */
        if (colWorld && g_fnRaycastClosestHit) {
            float dist = sqrtf(dx * dx + dz * dz);
            if (dist > 0.30f) {
                Vec3 rayOrg = { myOrg->x, myOrg->y + 1.35f, myOrg->z };
                Vec3 rayDir = { dx / dist, 0.0f, dz / dist };
                uint8_t params[RAYCAST_BUF_MAX];
                uint8_t result[RAYCAST_BUF_MAX];
                memset(params, 0, sizeof(params));
                memset(result, 0, sizeof(result));
                *(Vec3*)(params + g_offRayParamsOrigin)     = rayOrg;
                *(Vec3*)(params + g_offRayParamsDir)        = rayDir;
                *(float*)(params + g_offRayParamsDist)      = dist - 0.15f;
                *(uint32_t*)(params + g_offRayParamsFlags)  = (uint32_t)g_colVisionBlock;
                *(uint32_t*)(params + g_offRayParamsIgnore) = entityId;
                if (g_fnRaycastClosestHit(colWorld, params, result) &&
                    (*(const uint8_t*)(result + g_offRayResultBlocking) != 0)) {
                    continue;
                }
            }
        }
        return true;
    }
    return false;
}

static const char* get_primary_running_anim_name(const void* human);
static bool is_human_running_reload_anim(const void* human);
static bool is_human_running_special_action_anim(const void* human);
static bool is_human_using_heavy_or_bolt_animset(const void* human);

static bool ru_has_active_aim_order(uint32_t entityId) {
    if (entityId == 0) return false;

    void* gameServer = g_ppGameServer ? *g_ppGameServer : NULL;
    void* hsType = g_ppHumanServerType ? *g_ppHumanServerType : NULL;
    if (gameServer && hsType && g_offEntityPool >= 0 && g_offEntityOrigin >= 0 &&
        g_offHumanServerActionWaypoints >= 0 && g_offListPtrPtr >= 0 && g_offListPtrElements >= 0 &&
        g_offActionWpServerAction >= 0 && g_offActionType >= 0 &&
        g_actionLookAtDir >= 0 && g_actionLookAtDirLocked >= 0 && g_actionLookAtPoint >= 0) {
        void* hs = pool_lookup_human_server(entityId);
        if (!hs) return false;

        uint8_t* listBase = (uint8_t*)hs + g_offHumanServerActionWaypoints;
        int32_t count = *(const int32_t*)(listBase + g_offListPtrElements);
        void** items = *(void***)(listBase + g_offListPtrPtr);
        if (!items || count <= 0 || count >= 4096) return false;

        uint32_t lockOwner = (g_offHumanServerLookLockOwner >= 0)
            ? *(const uint32_t*)((const uint8_t*)hs + g_offHumanServerLookLockOwner)
            : 0u;
        bool lockFlagsActive = false;
        if (g_offHumanServerMoveFlags >= 0) {
            uint32_t mf = *(const uint32_t*)((const uint8_t*)hs + g_offHumanServerMoveFlags);
            uint32_t mask = 0u;
            if (g_moveFlagLockViewDir >= 0) mask |= (uint32_t)g_moveFlagLockViewDir;
            if (g_moveFlagLockAimDir >= 0)  mask |= (uint32_t)g_moveFlagLockAimDir;
            lockFlagsActive = (mask != 0u && (mf & mask) != 0u);
        }

        const Vec3* hOrg = (const Vec3*)((const uint8_t*)hs + g_offEntityOrigin);
        for (int32_t i = 0; i < count; ++i) {
            void* wp = items[i];
            if (!wp) continue;
            int32_t actType = *(const int32_t*)((const uint8_t*)wp + g_offActionWpServerAction + g_offActionType);
            if (actType != (int32_t)g_actionLookAtDir &&
                actType != (int32_t)g_actionLookAtDirLocked &&
                actType != (int32_t)g_actionLookAtPoint) {
                continue;
            }
            if (lockOwner != 0u && g_offEntityId >= 0) {
                uint32_t wpId = *(const uint32_t*)((const uint8_t*)wp + g_offEntityId);
                if (wpId == lockOwner) return true;
            }
            const Vec3* wOrg = (const Vec3*)((const uint8_t*)wp + g_offEntityOrigin);
            float dx = wOrg->x - hOrg->x;
            float dz = wOrg->z - hOrg->z;
            if (dx * dx + dz * dz <= 0.85f * 0.85f) {
                return true;
            }
            if (lockFlagsActive && actType != (int32_t)g_actionLookAtDir) {
                return true;
            }
        }
        return false;
    }

    /* Co-op Guest fallback (no GameServer): inspect client ActionWP_Client pool */
    void* gameClient = g_ppGameClient ? *g_ppGameClient : NULL;
    void* wpType = g_ppActionWpClientType ? *g_ppActionWpClientType : NULL;
    if (gameClient && wpType && g_offEntityPool >= 0 && g_offEntityOrigin >= 0 &&
        g_offActionWpClientAction >= 0 && g_offActionOwnerId >= 0 && g_offActionType >= 0 &&
        g_actionLookAtDir >= 0 && g_actionLookAtDirLocked >= 0 && g_actionLookAtPoint >= 0) {
        void* hc = pool_lookup_human(gameClient, entityId);
        if (!hc) return false;
        const Vec3* hOrg = (const Vec3*)((const uint8_t*)hc + g_offEntityOrigin);
        void** pool = (void**)((uint8_t*)gameClient + g_offEntityPool);
        for (uint32_t id = 1; id < 4096u; ++id) {
            void* ent = pool[id];
            if (!ent || entity_get_type(ent) != wpType) continue;
            uint8_t* actBase = (uint8_t*)ent + g_offActionWpClientAction;
            uint32_t ownerId = *(const uint32_t*)(actBase + g_offActionOwnerId);
            if (ownerId != entityId) continue;
            int32_t actType = *(const int32_t*)(actBase + g_offActionType);
            if (actType != (int32_t)g_actionLookAtDir &&
                actType != (int32_t)g_actionLookAtDirLocked &&
                actType != (int32_t)g_actionLookAtPoint) {
                continue;
            }
            const Vec3* wOrg = (const Vec3*)((const uint8_t*)ent + g_offEntityOrigin);
            float dx = wOrg->x - hOrg->x;
            float dz = wOrg->z - hOrg->z;
            if (dx * dx + dz * dz <= 0.85f * 0.85f) {
                return true;
            }
        }
    }
    return false;
}

/* Returns true only when the Human_Client's currently equipped item is a non-mounted FIREARM.
 * Prevents Ready Up from ever touching grenades/flashbangs/smokes, breaching charges, hammers,
 * bolt cutters, spy cameras, shields, or unarmed states. */
static bool is_human_equipped_firearm(const void* human) {
    if (!human || !g_eqpTypeReady) return true;
    if (g_offHumanMountedId >= 0) {
        uint32_t mounted = *(const uint32_t*)((const uint8_t*)human + g_offHumanMountedId);
        if (mounted != 0) return false;
    }
    if (g_offHumanEquippedSlot >= 0 && g_invMountedGun >= 0) {
        int32_t curSlot = *(const int32_t*)((const uint8_t*)human + g_offHumanEquippedSlot);
        if (curSlot == g_invMountedGun) return false;
    }
    const void* tmpl = *(const void* const*)((const uint8_t*)human + g_offHumanEquippedItem);
    if (!tmpl) return false;
    int32_t eqType = *(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType);
    return (eqType == g_eqpTypeFirearm);
}

/* Pre-OnNewStateReceived check using the incoming sHumanState::equippedItemSlot (which may
 * already point to a grenade/tool slot before Human_Client::m_pEquippedItem is updated). */
static bool is_state_equipped_firearm(const void* human, const uint8_t* state) {
    if (!human || !state || !g_eqpTypeReady) return true;
    int32_t slot = *(const int32_t*)(state + g_offStateEqpSlot);
    if (slot <= 0 || slot >= g_invNumValues) return false;
    if (g_invMountedGun >= 0 && slot == g_invMountedGun) return false;
    const void* tmpl = NULL;
    if (g_offHumanInventory >= 0 && g_offEqpClientItem >= 0 && g_szEquipmentClient > 0) {
        const uint8_t* inv = (const uint8_t*)human + g_offHumanInventory;
        tmpl = *(const void* const*)(inv + (size_t)slot * g_szEquipmentClient + g_offEqpClientItem);
    }
    if (!tmpl && g_offHumanEquippedSlot >= 0 && g_offHumanEquippedItem >= 0) {
        int32_t curSlot = *(const int32_t*)((const uint8_t*)human + g_offHumanEquippedSlot);
        if (curSlot == slot) {
            tmpl = *(const void* const*)((const uint8_t*)human + g_offHumanEquippedItem);
        }
    }
    if (!tmpl) return false;
    int32_t eqType = *(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType);
    return (eqType == g_eqpTypeFirearm);
}

static void apply_immediate_ready_pose(void* human, bool toReady) {
    if (!human || !g_callSetPrimaryAnim || g_inRefresh || !is_human_alive(human)) return;
    if (is_human_running_reload_anim(human) || !is_human_equipped_firearm(human)) return;
    const char* cur = get_primary_running_anim_name(human);
    if (!cur || strstr(cur, "weaponless") != NULL || strstr(cur, "unarmed") != NULL ||
        strstr(cur, "crouch") != NULL || strstr(cur, "sprint") != NULL ||
        strstr(cur, "walk") != NULL || strstr(cur, "run") != NULL ||
        strstr(cur, "reload") != NULL || strstr(cur, "fire") != NULL ||
        strstr(cur, "change") != NULL || strstr(cur, "melee") != NULL ||
        strstr(cur, "_hit") != NULL || strstr(cur, "grenade") != NULL ||
        strstr(cur, "throw") != NULL || strstr(cur, "breach") != NULL ||
        strstr(cur, "drag") != NULL || strstr(cur, "hammer") != NULL ||
        strstr(cur, "bolt_cutter") != NULL || strstr(cur, "crowbar") != NULL ||
        strstr(cur, "device") != NULL || strstr(cur, "torch") != NULL) {
        return;
    }
    g_inRefresh = true;
    g_callSetPrimaryAnim(human, toReady ? "idle_low" : "idle", 0, 0.0f, true);
    g_inRefresh = false;
}

static int32_t get_effective_primary_stance(const void* human) {
    TrackedUnit* u = find_or_track_unit(human);
    int32_t st = STANCE_LOW_PORT;
    if (u && is_replay_active() && g_playHasData) {
        replay_lookup_state(u->entityId, get_game_time_ms(), &st, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    } else if (u && coop_is_multiplayer() && !can_local_control(human)) {
        st = u->isRemoteSynced ? u->remotePrimary : STANCE_LOW_PORT;
    } else if (g_optMasterEnabled) {
        st = (u && u->stance != STANCE_INHERIT) ? u->stance : (int32_t)g_optGlobalPrimary;
    }
    /* When flagging a teammate, apply user's Teammate Flagging Stance preference:
     *   0 = High Ready (keeps High Port if unit is already High Port)
     *   1 = High Port
     *   2 = Unit's Compressed Stance (no override) */
    if (is_human_flagging_teammate_now(human)) {
        if (g_optTeammateStance == 0 && st != STANCE_HIGH_PORT) return STANCE_HIGH_READY;
        if (g_optTeammateStance == 1) return STANCE_HIGH_PORT;
    }
    /* Heavy belt-fed LMGs and long bolt-action sniper rifles fall back from diagonal High Ready
     * to Compressed Low Ready so extreme barrel/stock lengths never clip across the plate carrier. */
    if (st == STANCE_HIGH_READY && is_human_using_heavy_or_bolt_animset(human)) {
        st = STANCE_LOW_READY;
    }
    return st;
}

static int32_t get_effective_pistol_stance(const void* human) {
    TrackedUnit* u = find_or_track_unit(human);
    int32_t st = PISTOL_LOW_PORT;
    if (u && is_replay_active() && g_playHasData) {
        replay_lookup_state(u->entityId, get_game_time_ms(), NULL, &st, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    } else if (u && coop_is_multiplayer() && !can_local_control(human)) {
        st = u->isRemoteSynced ? u->remotePistol : PISTOL_LOW_PORT;
    } else if (g_optMasterEnabled) {
        if (u && u->stance != STANCE_INHERIT) {
            if (u->stance == STANCE_LOW_PORT)       st = PISTOL_LOW_PORT;
            else if (u->stance == STANCE_LOW_READY) st = PISTOL_LOW_READY;
            else                                    st = PISTOL_HIGH_READY;
        } else {
            st = (int32_t)g_optGlobalPistol;
        }
    }
    if (is_human_flagging_teammate_now(human) && g_optTeammateStance != 2) {
        return PISTOL_HIGH_READY;
    }
    /* Heavy belt-fed LMGs and long bolt-action sniper rifles fall back from diagonal High Ready
     * to Compressed Low Ready so extreme barrel/stock lengths never clip across the plate carrier. */
    if (st == STANCE_HIGH_READY && is_human_using_heavy_or_bolt_animset(human)) {
        st = STANCE_LOW_READY;
    }
    return st;
}

static void* get_primary_running_anim_ptr(const void* human) {
    if (!human || g_offEntityAnimMgr < 0 || g_offAnimMgrRunning < 0 ||
        g_offRunListData < 0 || g_offRunListCount < 0) {
        return NULL;
    }
    const void* mgr = *(const void* const*)((const uint8_t*)human + g_offEntityAnimMgr);
    if (!mgr) return NULL;
    const uint8_t* listPtr = (const uint8_t*)mgr + g_offAnimMgrRunning;
    int32_t count = *(const int32_t*)(listPtr + g_offRunListCount);
    if (count <= 0 || count > 32) return NULL;
    void* const* items = *(void* const* const*)(listPtr + g_offRunListData);
    if (!items) return NULL;
    return items[0];
}

static const char* get_primary_running_anim_name(const void* human) {
    if (g_offRunAnimName < 0 || g_offStaticStrBuf < 0) return NULL;
    void* item = get_primary_running_anim_ptr(human);
    if (!item) return NULL;
    return (const char*)((const uint8_t*)item + g_offRunAnimName + g_offStaticStrBuf);
}

static bool is_human_using_pistol_animset(const void* human);

static bool should_use_depressed_low_ready(const void* human) {
    if (!human || !is_depressed_low_ready_active_for_human(human)) return false;
    if (!is_human_equipped_firearm(human)) return false;
    if (is_human_undercover(human)) return false;
    if (is_human_running_reload_anim(human)) return false;
    bool isPistol = is_human_using_pistol_animset(human);
    if (g_optDepressedTarget == 1 && isPistol)  return false; /* Rifles Only */
    if (g_optDepressedTarget == 2 && !isPistol) return false; /* Pistols Only */
    /* If user prefers Full Canted Aim (Override Low Ready), let active rifle Canted Aim override True Low Ready */
    TrackedUnit* u = find_or_track_unit(human);
    int32_t effCantPri = (u && coop_is_multiplayer() && !can_local_control(human) && u->isRemoteSynced)
        ? u->remoteCantPriority : g_optCantPriority;
    if (!isPistol && effCantPri == 1 && is_canted_aim_active_for_human(human)) return false;
    if (u && (u->isNonReadyState || u->meleeInProgress)) return false;
    if (is_human_actively_aiming_at_target(human)) return false;
    return true;
}

static bool should_use_canted_aim(const void* human) {
    if (!human || !is_canted_aim_active_for_human(human)) return false;
    if (!is_human_equipped_firearm(human)) return false;
    if (is_human_using_pistol_animset(human)) return false;
    if (is_human_undercover(human)) return false;
    if (is_human_running_reload_anim(human)) return false;
    TrackedUnit* u = find_or_track_unit(human);
    if (u && (u->isNonReadyState || u->meleeInProgress)) return false;
    return true;
}

/* Smoothly swaps between Layer-1 True Low Ready, native flat ADS, and 45-deg Canted Aim
 * while preserving walk/strafe cycle phase (clipTime) so legs never stutter. */
static void refresh_unit_aim_pose(void* human) {
    if (!human || !g_callSetPrimaryAnim || g_inRefresh || !is_human_alive(human)) return;
    if (!is_human_equipped_firearm(human) || is_human_running_reload_anim(human)) return;

    void* curRun = get_primary_running_anim_ptr(human);
    if (!curRun || g_offRunAnimName < 0 || g_offStaticStrBuf < 0) return;
    const char* cur = (const char*)((const uint8_t*)curRun + g_offRunAnimName + g_offStaticStrBuf);
    if (!cur || !cur[0]) return;

    /* 0 = flat native aim, 1 = Layer 1 flat True Low Ready, 2 = Full Canted Aim, 3 = Canted True Low Ready */
    const char* handle = NULL;
    bool isWalkLoop = false;
    bool isPistolClip = false;
    int curMode = -1;

    if (strcmp(cur, "hr_rifle_lr_idle") == 0) {
        handle = "idle"; curMode = 1;
    } else if (strcmp(cur, "hr_pistol_lr_idle") == 0) {
        handle = "idle"; curMode = 1; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_cant_idle") == 0) {
        handle = "idle"; curMode = 2;
    } else if (strcmp(cur, "hr_rifle_cant_lr_idle") == 0) {
        handle = "idle"; curMode = 3;
    } else if (strcmp(cur, "rifle_character_idle_aim") == 0 || strcmp(cur, "rifle_character_idle_aim2") == 0 ||
               strcmp(cur, "sbr_c_clamp_idle_usf") == 0 || strcmp(cur, "longBarrel_aim") == 0 ||
               strcmp(cur, "bullpup_idle_usf") == 0) {
        handle = "idle"; curMode = 0;
    } else if (strcmp(cur, "pistol_character_idle_aim") == 0 || strcmp(cur, "pistol_character_idle_aim2") == 0) {
        handle = "idle"; curMode = 0; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_lr_walk_f") == 0) {
        handle = "walk"; isWalkLoop = true; curMode = 1;
    } else if (strcmp(cur, "hr_pistol_lr_walk_f") == 0) {
        handle = "walk"; isWalkLoop = true; curMode = 1; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_cant_walk_f") == 0) {
        handle = "walk"; isWalkLoop = true; curMode = 2;
    } else if (strcmp(cur, "hr_rifle_cant_lr_walk_f") == 0) {
        handle = "walk"; isWalkLoop = true; curMode = 3;
    } else if (strcmp(cur, "rifle_character_walk_aim_f") == 0) {
        handle = "walk"; isWalkLoop = true; curMode = 0;
    } else if (strcmp(cur, "pistol_character_walk_aim_f") == 0) {
        handle = "walk"; isWalkLoop = true; curMode = 0; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_lr_walk_b") == 0) {
        handle = "walk_b"; isWalkLoop = true; curMode = 1;
    } else if (strcmp(cur, "hr_pistol_lr_walk_b") == 0) {
        handle = "walk_b"; isWalkLoop = true; curMode = 1; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_cant_walk_b") == 0) {
        handle = "walk_b"; isWalkLoop = true; curMode = 2;
    } else if (strcmp(cur, "hr_rifle_cant_lr_walk_b") == 0) {
        handle = "walk_b"; isWalkLoop = true; curMode = 3;
    } else if (strcmp(cur, "rifle_character_walk_aim_b") == 0) {
        handle = "walk_b"; isWalkLoop = true; curMode = 0;
    } else if (strcmp(cur, "pistol_character_walk_aim_b") == 0) {
        handle = "walk_b"; isWalkLoop = true; curMode = 0; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_lr_walk_l") == 0) {
        handle = "strafe_l"; isWalkLoop = true; curMode = 1;
    } else if (strcmp(cur, "hr_pistol_lr_walk_l") == 0) {
        handle = "strafe_l"; isWalkLoop = true; curMode = 1; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_cant_walk_l") == 0) {
        handle = "strafe_l"; isWalkLoop = true; curMode = 2;
    } else if (strcmp(cur, "hr_rifle_cant_lr_walk_l") == 0) {
        handle = "strafe_l"; isWalkLoop = true; curMode = 3;
    } else if (strcmp(cur, "rifle_character_walk_aim_l") == 0 || strcmp(cur, "longBarrel_walk_L") == 0) {
        handle = "strafe_l"; isWalkLoop = true; curMode = 0;
    } else if (strcmp(cur, "pistol_character_walk_aim_l") == 0) {
        handle = "strafe_l"; isWalkLoop = true; curMode = 0; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_lr_walk_r") == 0) {
        handle = "strafe_r"; isWalkLoop = true; curMode = 1;
    } else if (strcmp(cur, "hr_pistol_lr_walk_r") == 0) {
        handle = "strafe_r"; isWalkLoop = true; curMode = 1; isPistolClip = true;
    } else if (strcmp(cur, "hr_rifle_cant_walk_r") == 0) {
        handle = "strafe_r"; isWalkLoop = true; curMode = 2;
    } else if (strcmp(cur, "hr_rifle_cant_lr_walk_r") == 0) {
        handle = "strafe_r"; isWalkLoop = true; curMode = 3;
    } else if (strcmp(cur, "rifle_character_walk_aim_r") == 0 || strcmp(cur, "longBarrel_walk_R") == 0) {
        handle = "strafe_r"; isWalkLoop = true; curMode = 0;
    } else if (strcmp(cur, "pistol_character_walk_aim_r") == 0) {
        handle = "strafe_r"; isWalkLoop = true; curMode = 0; isPistolClip = true;
    }

    if (!handle || curMode < 0) return;

    int wantMode = 0;
    if (should_use_depressed_low_ready(human)) {
        if (!isPistolClip && should_use_canted_aim(human)) {
            wantMode = 3;
        } else {
            wantMode = 1;
        }
    } else if (!isPistolClip && should_use_canted_aim(human)) {
        wantMode = 2;
    }
    if (curMode == wantMode) return;

    float prevTime = 0.0f;
    if (isWalkLoop && g_offRunAnimClipTime >= 0) {
        prevTime = *(const float*)((const uint8_t*)curRun + g_offRunAnimClipTime);
    }

    g_inRefresh = true;
    void* newRun = g_callSetPrimaryAnim(human, handle, 0, 0.0f, true);
    g_inRefresh = false;

    if (isWalkLoop && newRun && g_offRunAnimClipTime >= 0 && g_offRunAnimClipEndTime >= 0 && prevTime > 0.0f) {
        float endTime = *(const float*)((const uint8_t*)newRun + g_offRunAnimClipEndTime);
        if (endTime > 0.05f) {
            if (prevTime >= endTime) prevTime = fmodf(prevTime, endTime);
            *(float*)((uint8_t*)newRun + g_offRunAnimClipTime) = prevTime;
        }
    }
}

static bool is_human_running_reload_anim(const void* human) {
    if (!human || g_offEntityAnimMgr < 0 || g_offAnimMgrRunning < 0 ||
        g_offRunListData < 0 || g_offRunListCount < 0 || g_offRunAnimName < 0 || g_offStaticStrBuf < 0) {
        return false;
    }
    const void* mgr = *(const void* const*)((const uint8_t*)human + g_offEntityAnimMgr);
    if (!mgr) return false;
    const uint8_t* listPtr = (const uint8_t*)mgr + g_offAnimMgrRunning;
    int32_t count = *(const int32_t*)(listPtr + g_offRunListCount);
    if (count <= 0 || count > 32) return false;
    void* const* items = *(void* const* const*)(listPtr + g_offRunListData);
    if (!items) return false;
    for (int32_t i = 0; i < count; ++i) {
        if (!items[i]) continue;
        const char* nm = (const char*)((const uint8_t*)items[i] + g_offRunAnimName + g_offStaticStrBuf);
        if (nm && nm[0] && strstr(nm, "reload") != NULL) {
            return true;
        }
    }
    return false;
}

static bool is_human_running_crouch_anim(const void* human) {
    const char* cur = get_primary_running_anim_name(human);
    return (cur && cur[0] && strstr(cur, "crouch") != NULL);
}

static bool is_human_running_special_action_anim(const void* human) {
    const char* cur = get_primary_running_anim_name(human);
    if (!cur || !cur[0]) return false;
    return (strstr(cur, "change_") != NULL ||
            strstr(cur, "door") != NULL ||
            strstr(cur, "kick") != NULL ||
            strstr(cur, "drag") != NULL ||
            strstr(cur, "throw") != NULL ||
            strstr(cur, "grenade") != NULL ||
            strstr(cur, "breach") != NULL ||
            strstr(cur, "hammer") != NULL ||
            strstr(cur, "bolt_cutter") != NULL ||
            strstr(cur, "crowbar") != NULL ||
            strstr(cur, "device") != NULL ||
            strstr(cur, "torch") != NULL);
}

static void refresh_unit_pose_if_ready(void* human) {
    if (!human || !g_callSetPrimaryAnim || g_inRefresh || !is_human_alive(human)) return;
    const char* cur = get_primary_running_anim_name(human);
    if (!cur || !cur[0]) return;

    g_inRefresh = true;
    if (strcmp(cur, "rifle_character_idle_low") == 0 ||
        strncmp(cur, "rifle_character_idle_low_", 25) == 0 ||
        strcmp(cur, "longBarrel_idle_raise") == 0 ||
        strcmp(cur, "hr_rifle_idle_hr") == 0 ||
        strcmp(cur, "hr_rifle_idle_hp") == 0 ||
        strcmp(cur, "hr_rifle_idle_lrc") == 0 ||
        strcmp(cur, "hr_rifle_cant_idle_lrc") == 0 ||
        strcmp(cur, "pistol_character_idle_low") == 0 ||
        strncmp(cur, "pistol_character_idle_low_", 26) == 0 ||
        strcmp(cur, "hr_pistol_idle_hr") == 0 ||
        strcmp(cur, "hr_pistol_idle_lrc") == 0) {
        g_callSetPrimaryAnim(human, "idle_low", 0, 0.0f, true);
    } else if (strcmp(cur, "rifle_character_walk_low_f") == 0 ||
               strcmp(cur, "sbr_c_clamp_walk_usf") == 0 ||
               strcmp(cur, "longBarrel_walk") == 0 ||
               strcmp(cur, "hr_rifle_walk_hr") == 0 ||
               strcmp(cur, "hr_rifle_walk_hp") == 0 ||
               strcmp(cur, "hr_rifle_walk_lrc") == 0 ||
               strcmp(cur, "hr_rifle_cant_walk_lrc") == 0 ||
               strcmp(cur, "pistol_character_walk_low_f") == 0 ||
               strcmp(cur, "hr_pistol_walk_hr") == 0 ||
               strcmp(cur, "hr_pistol_walk_lrc") == 0) {
        g_callSetPrimaryAnim(human, "walk_low", 0, 0.0f, true);
    } else if (strcmp(cur, "rifle_character_sprint_f") == 0 ||
               strcmp(cur, "hr_rifle_tac_sprint") == 0 ||
               strcmp(cur, "pistol_character_sprint_f") == 0 ||
               strcmp(cur, "hr_pistol_tac_sprint") == 0) {
        g_callSetPrimaryAnim(human, "sprint", 0, 0.0f, true);
    } else {
        g_inRefresh = false;
        refresh_unit_aim_pose(human);
        return;
    }
    g_inRefresh = false;
}

static void refresh_all_tracked_units(void) {
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gc) return;
    for (int i = 0; i < g_unitCount; ++i) {
        void* h = pool_lookup_human(gc, g_units[i].entityId);
        if (h && is_friendly_human(h)) {
            refresh_unit_pose_if_ready(h);
        }
    }
}

static int32_t get_effective_melee_style_local(const TrackedUnit* u) {
    if (!g_optMasterEnabled) return MELEE_STYLE_VANILLA;
    if (u && u->meleeStyleMode >= 0) return u->meleeStyleMode;
    return (int32_t)g_optMeleeStyle;
}

static int32_t get_effective_melee_style(const void* human) {
    TrackedUnit* u = find_or_track_unit(human);
    if (u && is_replay_active() && g_playHasData) {
        int32_t ms = MELEE_STYLE_VANILLA;
        replay_lookup_state(u->entityId, get_game_time_ms(), NULL, NULL, NULL, NULL, NULL, &ms, NULL, NULL, NULL, NULL, NULL);
        return ms;
    }
    if (u && coop_is_multiplayer() && !can_local_control(human)) {
        return u->isRemoteSynced ? u->remoteMeleeStyle : MELEE_STYLE_VANILLA;
    }
    return get_effective_melee_style_local(u);
}

static bool is_human_using_pistol_animset(const void* human) {
    if (!human || g_offEntityAnimSet < 0 || g_offAnimSetName < 0 || g_offHashedStrPtr < 0) {
        return false;
    }
    const void* animSet = *(const void* const*)((const uint8_t*)human + g_offEntityAnimSet);
    if (!animSet) return false;
    const char* setName = *(const char* const*)((const uint8_t*)animSet + g_offAnimSetName + g_offHashedStrPtr);
    if (!setName || !setName[0]) return false;
    if (strncmp(setName, "pistol", 6) == 0 && strstr(setName, "shield") == NULL) {
        return true;
    }
    return false;
}

static bool is_human_using_shield_animset(const void* human) {
    if (!human || g_offEntityAnimSet < 0 || g_offAnimSetName < 0 || g_offHashedStrPtr < 0) {
        return false;
    }
    const void* animSet = *(const void* const*)((const uint8_t*)human + g_offEntityAnimSet);
    if (!animSet) return false;
    const char* setName = *(const char* const*)((const uint8_t*)animSet + g_offAnimSetName + g_offHashedStrPtr);
    if (!setName || !setName[0]) return false;
    return (strstr(setName, "shield") != NULL || strstr(setName, "Shield") != NULL);
}

static bool is_human_using_heavy_or_bolt_animset(const void* human) {
    if (!human || g_offEntityAnimSet < 0 || g_offAnimSetName < 0 || g_offHashedStrPtr < 0) {
        return false;
    }
    const void* animSet = *(const void* const*)((const uint8_t*)human + g_offEntityAnimSet);
    if (!animSet) return false;
    const char* setName = *(const char* const*)((const uint8_t*)animSet + g_offAnimSetName + g_offHashedStrPtr);
    if (!setName || !setName[0]) return false;
    return (strstr(setName, "bolt") != NULL || strstr(setName, "Bolt") != NULL ||
            strstr(setName, "sniper") != NULL || strstr(setName, "Sniper") != NULL ||
            strstr(setName, "lmg") != NULL || strstr(setName, "LMG") != NULL ||
            strstr(setName, "usf_saw") != NULL || strstr(setName, "launcher") != NULL);
}

static const void* pick_rifle_compressed_clip(int32_t st, int hrIdx, int hpIdx, int lrcIdx, const void* origInfo) {
    const void* c = NULL;
    if (st == STANCE_HIGH_READY)     c = g_clips[hrIdx];
    else if (st == STANCE_HIGH_PORT) c = g_clips[hpIdx];
    else if (st == STANCE_LOW_READY) c = g_clips[lrcIdx];
    return c ? c : origInfo;
}

static const void* pick_pistol_compressed_clip(int32_t st, int hrIdx, int lrcIdx, const void* origInfo) {
    const void* c = NULL;
    if (st == PISTOL_HIGH_READY)     c = g_clips[hrIdx];
    else if (st == PISTOL_LOW_READY) c = g_clips[lrcIdx];
    return c ? c : origInfo;
}

static const void* pick_pistol_trans_clip(int32_t st, int hrIdx, int lrcIdx, int lpIdx, const void* origInfo) {
    const void* c = g_clips[lpIdx];
    if (st == PISTOL_HIGH_READY)     c = g_clips[hrIdx];
    else if (st == PISTOL_LOW_READY) c = g_clips[lrcIdx];
    return c ? c : origInfo;
}

static const void* pick_rifle_cant_trans_clip(int32_t st, int hrIdx, int hpIdx, int lrcIdx, int lpIdx, const void* origInfo) {
    const void* c = g_clips[lpIdx];
    if (st == STANCE_HIGH_READY)     c = g_clips[hrIdx];
    else if (st == STANCE_HIGH_PORT) c = g_clips[hpIdx];
    else if (st == STANCE_LOW_READY) c = g_clips[lrcIdx];
    return c ? c : origInfo;
}

/* --- Core animation clip remapping --- */

static const void* remap_anim_info(void* human, const char* handle, const void* origInfo) {
    if (!human || !origInfo) return origInfo;
    if (!is_friendly_human(human)) return origInfo;
    /* In replays with recorded data, follow recorded masterEnabled; otherwise allow remote partner sync */
    if (is_replay_active() && g_playHasData) {
        if (!replay_header_master_enabled()) return origInfo;
    } else if (!g_optMasterEnabled && can_local_control(human)) {
        return origInfo;
    }

    if (!g_clipsResolved) resolve_custom_clips();
    if (!g_clipsResolved) return origInfo;

    const char* name = get_anim_info_name(origInfo);
    if (!name || !name[0]) return origInfo;
    /* Never remap ballistic shield animation sets (vanilla, HRT, Blue Vector, etc.) */
    if (is_human_using_shield_animset(human)) return origInfo;

    /* Muzzle Strike Variations: intercept rifle_character_hit (shared by rifle & pistol sets;
     * pistol_shield_character_hit and melee_character_hit_* / knife swings are left untouched). */
    if (strcmp(name, "rifle_character_hit") == 0) {
        if (get_effective_melee_style(human) != MELEE_STYLE_MUZZLE_STRIKE) return origInfo;
        TrackedUnit* u = find_or_track_unit(human);
        bool fromReady  = u ? u->meleeFromReady  : false;
        bool fromDepLr  = u ? u->meleeFromDepLr  : false;
        bool fromCantLr = u ? u->meleeFromCantLr : false;
        bool isCanted   = u ? u->meleeCanted     : (is_canted_aim_active_for_human(human) && !is_human_undercover(human));
        if (u && is_replay_active() && g_playHasData) {
            int32_t mfl = -1;
            bool repDlr = false, repAim = false, repCnt = false;
            replay_lookup_state(u->entityId, get_game_time_ms(), NULL, NULL, NULL, NULL, NULL, NULL, &mfl, &repDlr, &repAim, NULL, &repCnt);
            if (mfl >= 0) {
                fromReady = ((mfl & 0x02) != 0);
                if ((mfl & 0x20) != 0) {
                    fromDepLr  = ((mfl & 0x04) != 0);
                    fromCantLr = ((mfl & 0x08) != 0);
                    isCanted   = ((mfl & 0x10) != 0);
                } else {
                    isCanted   = repCnt && !is_human_undercover(human);
                    fromDepLr  = !fromReady && repDlr && !repAim;
                    fromCantLr = fromDepLr && isCanted;
                }
            }
        }
        if (is_human_using_pistol_animset(human)) {
            if (fromReady) {
                int32_t pst = get_effective_pistol_stance(human);
                int clipIdx = CLIP_PISTOL_MELEE_LP;
                if (pst == PISTOL_HIGH_READY)     clipIdx = CLIP_PISTOL_MELEE_HR;
                else if (pst == PISTOL_LOW_READY) clipIdx = CLIP_PISTOL_MELEE_LRC;
                return g_clips[clipIdx] ? g_clips[clipIdx] : origInfo;
            }
            if (fromDepLr) {
                return g_clips[CLIP_PISTOL_MELEE_DEP_LR] ? g_clips[CLIP_PISTOL_MELEE_DEP_LR] : origInfo;
            }
            return g_clips[CLIP_PISTOL_MELEE_AIM] ? g_clips[CLIP_PISTOL_MELEE_AIM] : origInfo;
        } else {
            int32_t rst = (u && u->meleePriStance >= 0) ? u->meleePriStance : get_effective_primary_stance(human);
            if (isCanted && is_human_equipped_firearm(human) && !is_human_undercover(human)) {
                if (fromReady) {
                    int clipIdx = CLIP_RIFLE_MELEE_CANT_LP;
                    if (rst == STANCE_HIGH_READY)     clipIdx = CLIP_RIFLE_MELEE_CANT_HR;
                    else if (rst == STANCE_HIGH_PORT) clipIdx = CLIP_RIFLE_MELEE_CANT_HP;
                    else if (rst == STANCE_LOW_READY) clipIdx = CLIP_RIFLE_MELEE_CANT_LRC;
                    return g_clips[clipIdx] ? g_clips[clipIdx] : origInfo;
                }
                if (fromDepLr || fromCantLr) {
                    return g_clips[CLIP_RIFLE_MELEE_CANT_LR] ? g_clips[CLIP_RIFLE_MELEE_CANT_LR] : origInfo;
                }
                return g_clips[CLIP_RIFLE_MELEE_CANT_AIM] ? g_clips[CLIP_RIFLE_MELEE_CANT_AIM] : origInfo;
            }
            if (fromReady) {
                int clipIdx = CLIP_RIFLE_MELEE_LP;
                if (rst == STANCE_HIGH_READY)     clipIdx = CLIP_RIFLE_MELEE_HR;
                else if (rst == STANCE_HIGH_PORT) clipIdx = CLIP_RIFLE_MELEE_HP;
                else if (rst == STANCE_LOW_READY) clipIdx = CLIP_RIFLE_MELEE_LRC;
                return g_clips[clipIdx] ? g_clips[clipIdx] : origInfo;
            }
            if (fromDepLr) {
                return g_clips[CLIP_RIFLE_MELEE_DEP_LR] ? g_clips[CLIP_RIFLE_MELEE_DEP_LR] : origInfo;
            }
            return g_clips[CLIP_RIFLE_MELEE_AIM] ? g_clips[CLIP_RIFLE_MELEE_AIM] : origInfo;
        }
    }

    /* Rifle / Shotgun / SMG / PDW (primary OR secondary PDW!) */
    if (strncmp(name, "rifle_character_", 16) == 0) {
        const char* suf = name + 16;

        /* Tactical Sprint is independent of Low/High Ready/High Port stance,
         * but undercover/covert operators always keep the native sprint animation. */
        if (strcmp(suf, "sprint_f") == 0 || strncmp(suf, "sprint_f_", 9) == 0) {
            if (is_human_undercover(human) || !is_tac_sprint_active_for_human(human)) return origInfo;
            return g_clips[CLIP_RIFLE_TAC_SPRINT] ? g_clips[CLIP_RIFLE_TAC_SPRINT] : origInfo;
        }

        /* Standing Canted Firing (~45 deg inward roll, preserves native recoil kick) */
        if (strcmp(suf, "fire") == 0) {
            if (!should_use_canted_aim(human)) return origInfo;
            return g_clips[CLIP_RIFLE_CANT_FIRE] ? g_clips[CLIP_RIFLE_CANT_FIRE] : origInfo;
        }

        /* Layer 1 (True Low Ready / Canted True Low Ready when non-aiming) -> else Full Canted Aim (~45 deg) -> else native flat ADS */
        if (strcmp(suf, "idle_aim") == 0 || strcmp(suf, "idle_aim2") == 0) {
            if (should_use_depressed_low_ready(human)) {
                if (should_use_canted_aim(human)) {
                    return g_clips[CLIP_RIFLE_CANT_LR_IDLE] ? g_clips[CLIP_RIFLE_CANT_LR_IDLE] : origInfo;
                }
                return g_clips[CLIP_RIFLE_LR_IDLE] ? g_clips[CLIP_RIFLE_LR_IDLE] : origInfo;
            }
            if (should_use_canted_aim(human)) {
                return g_clips[CLIP_RIFLE_CANT_IDLE] ? g_clips[CLIP_RIFLE_CANT_IDLE] : origInfo;
            }
            return origInfo;
        }
        if (strcmp(suf, "walk_aim_f") == 0) {
            if (should_use_depressed_low_ready(human)) {
                if (should_use_canted_aim(human)) {
                    return g_clips[CLIP_RIFLE_CANT_LR_WALK_F] ? g_clips[CLIP_RIFLE_CANT_LR_WALK_F] : origInfo;
                }
                return g_clips[CLIP_RIFLE_LR_WALK_F] ? g_clips[CLIP_RIFLE_LR_WALK_F] : origInfo;
            }
            if (should_use_canted_aim(human)) {
                return g_clips[CLIP_RIFLE_CANT_WALK_F] ? g_clips[CLIP_RIFLE_CANT_WALK_F] : origInfo;
            }
            return origInfo;
        }
        if (strcmp(suf, "walk_aim_b") == 0) {
            if (should_use_depressed_low_ready(human)) {
                if (should_use_canted_aim(human)) {
                    return g_clips[CLIP_RIFLE_CANT_LR_WALK_B] ? g_clips[CLIP_RIFLE_CANT_LR_WALK_B] : origInfo;
                }
                return g_clips[CLIP_RIFLE_LR_WALK_B] ? g_clips[CLIP_RIFLE_LR_WALK_B] : origInfo;
            }
            if (should_use_canted_aim(human)) {
                return g_clips[CLIP_RIFLE_CANT_WALK_B] ? g_clips[CLIP_RIFLE_CANT_WALK_B] : origInfo;
            }
            return origInfo;
        }
        if (strcmp(suf, "walk_aim_l") == 0) {
            if (should_use_depressed_low_ready(human)) {
                if (should_use_canted_aim(human)) {
                    return g_clips[CLIP_RIFLE_CANT_LR_WALK_L] ? g_clips[CLIP_RIFLE_CANT_LR_WALK_L] : origInfo;
                }
                return g_clips[CLIP_RIFLE_LR_WALK_L] ? g_clips[CLIP_RIFLE_LR_WALK_L] : origInfo;
            }
            if (should_use_canted_aim(human)) {
                return g_clips[CLIP_RIFLE_CANT_WALK_L] ? g_clips[CLIP_RIFLE_CANT_WALK_L] : origInfo;
            }
            return origInfo;
        }
        if (strcmp(suf, "walk_aim_r") == 0) {
            if (should_use_depressed_low_ready(human)) {
                if (should_use_canted_aim(human)) {
                    return g_clips[CLIP_RIFLE_CANT_LR_WALK_R] ? g_clips[CLIP_RIFLE_CANT_LR_WALK_R] : origInfo;
                }
                return g_clips[CLIP_RIFLE_LR_WALK_R] ? g_clips[CLIP_RIFLE_LR_WALK_R] : origInfo;
            }
            if (should_use_canted_aim(human)) {
                return g_clips[CLIP_RIFLE_CANT_WALK_R] ? g_clips[CLIP_RIFLE_CANT_WALK_R] : origInfo;
            }
            return origInfo;
        }

        /* Layer 2: Compressed / Guarded stance & Simultaneous Ready <-> Canted Aim transitions */
        int32_t st = get_effective_primary_stance(human);
        bool cantTrans = is_canted_aim_active_for_human(human) &&
                         is_human_equipped_firearm(human) &&
                         !is_human_using_pistol_animset(human) &&
                         !is_human_undercover(human);

        if (strcmp(suf, "lower_weapon") == 0) {
            if (cantTrans) {
                if (should_use_depressed_low_ready(human)) {
                    return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_CANT_LR_LOWER_HR, CLIP_RIFLE_CANT_LR_LOWER_HP,
                                                      CLIP_RIFLE_CANT_LR_LOWER_LRC, CLIP_RIFLE_CANT_LR_LOWER_LP, origInfo);
                }
                return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_CANT_LOWER_HR, CLIP_RIFLE_CANT_LOWER_HP,
                                                  CLIP_RIFLE_CANT_LOWER_LRC, CLIP_RIFLE_CANT_LOWER_LP, origInfo);
            }
            if (should_use_depressed_low_ready(human)) {
                return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_LR_LOWER_HR, CLIP_RIFLE_LR_LOWER_HP,
                                                  CLIP_RIFLE_LR_LOWER_LRC, CLIP_RIFLE_LR_LOWER_LP, origInfo);
            }
            if (st == STANCE_LOW_PORT) return origInfo;
            return pick_rifle_compressed_clip(st, CLIP_RIFLE_LOWER_HR, CLIP_RIFLE_LOWER_HP, CLIP_RIFLE_LOWER_LRC, origInfo);
        }
        if (strcmp(suf, "raise_weapon") == 0) {
            if (cantTrans) {
                if (should_use_depressed_low_ready(human)) {
                    return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_CANT_LR_RAISE_HR, CLIP_RIFLE_CANT_LR_RAISE_HP,
                                                      CLIP_RIFLE_CANT_LR_RAISE_LRC, CLIP_RIFLE_CANT_LR_RAISE_LP, origInfo);
                }
                return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_CANT_RAISE_HR, CLIP_RIFLE_CANT_RAISE_HP,
                                                  CLIP_RIFLE_CANT_RAISE_LRC, CLIP_RIFLE_CANT_RAISE_LP, origInfo);
            }
            if (should_use_depressed_low_ready(human)) {
                return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_LR_RAISE_HR, CLIP_RIFLE_LR_RAISE_HP,
                                                  CLIP_RIFLE_LR_RAISE_LRC, CLIP_RIFLE_LR_RAISE_LP, origInfo);
            }
            if (st == STANCE_LOW_PORT) return origInfo;
            return pick_rifle_compressed_clip(st, CLIP_RIFLE_RAISE_HR, CLIP_RIFLE_RAISE_HP, CLIP_RIFLE_RAISE_LRC, origInfo);
        }

        if (st == STANCE_LOW_PORT) return origInfo;

        if (strcmp(suf, "idle_low") == 0 || strncmp(suf, "idle_low_", 9) == 0) {
            if (st == STANCE_LOW_READY && cantTrans && g_clips[CLIP_RIFLE_CANT_IDLE_LRC]) {
                return g_clips[CLIP_RIFLE_CANT_IDLE_LRC];
            }
            return pick_rifle_compressed_clip(st, CLIP_RIFLE_IDLE_HR, CLIP_RIFLE_IDLE_HP, CLIP_RIFLE_IDLE_LRC, origInfo);
        }
        if (strcmp(suf, "walk_low_f") == 0) {
            if (st == STANCE_LOW_READY && cantTrans && g_clips[CLIP_RIFLE_CANT_WALK_LRC]) {
                return g_clips[CLIP_RIFLE_CANT_WALK_LRC];
            }
            return pick_rifle_compressed_clip(st, CLIP_RIFLE_WALK_HR, CLIP_RIFLE_WALK_HP, CLIP_RIFLE_WALK_LRC, origInfo);
        }
        return origInfo;
    }

    /* Mod 3424336843 (Project ARES) custom rifle sets (bolt-actions & crouch-fire sets excluded) */
    if (strcmp(name, "sbr_c_clamp_walk_usf") == 0 ||
        strcmp(name, "sbr_c_clamp_idle_usf") == 0 ||
        strcmp(name, "sbr_c_clamp_fire_usf") == 0 ||
        strcmp(name, "longBarrel_walk") == 0 ||
        strcmp(name, "longBarrel_walk_L") == 0 ||
        strcmp(name, "longBarrel_walk_R") == 0 ||
        strcmp(name, "longBarrel_idle_raise") == 0 ||
        strcmp(name, "longBarrel_aim") == 0 ||
        strcmp(name, "bullpup_idle_usf") == 0 ||
        strcmp(name, "bullpup_aim_usf") == 0) {
        int32_t st = get_effective_primary_stance(human);
        bool cantTrans = is_canted_aim_active_for_human(human) &&
                         is_human_equipped_firearm(human) &&
                         !is_human_using_pistol_animset(human) &&
                         !is_human_undercover(human);

        /* Standing Canted Firing for ARES SBR / Bullpup */
        if (strcmp(name, "sbr_c_clamp_fire_usf") == 0 || strcmp(name, "bullpup_aim_usf") == 0) {
            if (!should_use_canted_aim(human)) return origInfo;
            return g_clips[CLIP_RIFLE_CANT_FIRE] ? g_clips[CLIP_RIFLE_CANT_FIRE] : origInfo;
        }

        /* Layer-1 True Low Ready & Canted Aim for ARES SBR / LongBarrel / Bullpup idle & strafe */
        if ((strcmp(name, "sbr_c_clamp_idle_usf") == 0 || strcmp(name, "longBarrel_aim") == 0 ||
             strcmp(name, "bullpup_idle_usf") == 0) &&
            (!handle || strcmp(handle, "idle") == 0)) {
            if (should_use_depressed_low_ready(human)) {
                if (should_use_canted_aim(human)) {
                    return g_clips[CLIP_RIFLE_CANT_LR_IDLE] ? g_clips[CLIP_RIFLE_CANT_LR_IDLE] : origInfo;
                }
                return g_clips[CLIP_RIFLE_LR_IDLE] ? g_clips[CLIP_RIFLE_LR_IDLE] : origInfo;
            }
            if (should_use_canted_aim(human)) {
                return g_clips[CLIP_RIFLE_CANT_IDLE] ? g_clips[CLIP_RIFLE_CANT_IDLE] : origInfo;
            }
            return origInfo;
        }
        if (strcmp(name, "longBarrel_walk_L") == 0) {
            if (should_use_depressed_low_ready(human)) {
                if (should_use_canted_aim(human)) {
                    return g_clips[CLIP_RIFLE_CANT_LR_WALK_L] ? g_clips[CLIP_RIFLE_CANT_LR_WALK_L] : origInfo;
                }
                return g_clips[CLIP_RIFLE_LR_WALK_L] ? g_clips[CLIP_RIFLE_LR_WALK_L] : origInfo;
            }
            if (should_use_canted_aim(human)) {
                return g_clips[CLIP_RIFLE_CANT_WALK_L] ? g_clips[CLIP_RIFLE_CANT_WALK_L] : origInfo;
            }
            return origInfo;
        }
        if (strcmp(name, "longBarrel_walk_R") == 0) {
            if (should_use_depressed_low_ready(human)) {
                if (should_use_canted_aim(human)) {
                    return g_clips[CLIP_RIFLE_CANT_LR_WALK_R] ? g_clips[CLIP_RIFLE_CANT_LR_WALK_R] : origInfo;
                }
                return g_clips[CLIP_RIFLE_LR_WALK_R] ? g_clips[CLIP_RIFLE_LR_WALK_R] : origInfo;
            }
            if (should_use_canted_aim(human)) {
                return g_clips[CLIP_RIFLE_CANT_WALK_R] ? g_clips[CLIP_RIFLE_CANT_WALK_R] : origInfo;
            }
            return origInfo;
        }

        if (strcmp(name, "longBarrel_aim") == 0 || strcmp(name, "bullpup_idle_usf") == 0) {
            if (handle && strcmp(handle, "lowerweapon") == 0) {
                if (cantTrans) {
                    if (should_use_depressed_low_ready(human)) {
                        return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_CANT_LR_LOWER_HR, CLIP_RIFLE_CANT_LR_LOWER_HP,
                                                          CLIP_RIFLE_CANT_LR_LOWER_LRC, CLIP_RIFLE_CANT_LR_LOWER_LP, origInfo);
                    }
                    return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_CANT_LOWER_HR, CLIP_RIFLE_CANT_LOWER_HP,
                                                      CLIP_RIFLE_CANT_LOWER_LRC, CLIP_RIFLE_CANT_LOWER_LP, origInfo);
                }
                if (should_use_depressed_low_ready(human)) {
                    return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_LR_LOWER_HR, CLIP_RIFLE_LR_LOWER_HP,
                                                      CLIP_RIFLE_LR_LOWER_LRC, CLIP_RIFLE_LR_LOWER_LP, origInfo);
                }
                if (st == STANCE_LOW_PORT) return origInfo;
                return pick_rifle_compressed_clip(st, CLIP_RIFLE_LOWER_HR, CLIP_RIFLE_LOWER_HP, CLIP_RIFLE_LOWER_LRC, origInfo);
            }
            if (handle && strcmp(handle, "raiseweapon") == 0) {
                if (cantTrans) {
                    if (should_use_depressed_low_ready(human)) {
                        return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_CANT_LR_RAISE_HR, CLIP_RIFLE_CANT_LR_RAISE_HP,
                                                          CLIP_RIFLE_CANT_LR_RAISE_LRC, CLIP_RIFLE_CANT_LR_RAISE_LP, origInfo);
                    }
                    return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_CANT_RAISE_HR, CLIP_RIFLE_CANT_RAISE_HP,
                                                      CLIP_RIFLE_CANT_RAISE_LRC, CLIP_RIFLE_CANT_RAISE_LP, origInfo);
                }
                if (should_use_depressed_low_ready(human)) {
                    return pick_rifle_cant_trans_clip(st, CLIP_RIFLE_LR_RAISE_HR, CLIP_RIFLE_LR_RAISE_HP,
                                                      CLIP_RIFLE_LR_RAISE_LRC, CLIP_RIFLE_LR_RAISE_LP, origInfo);
                }
                if (st == STANCE_LOW_PORT) return origInfo;
                return pick_rifle_compressed_clip(st, CLIP_RIFLE_RAISE_HR, CLIP_RIFLE_RAISE_HP, CLIP_RIFLE_RAISE_LRC, origInfo);
            }
        }
        if (st == STANCE_LOW_PORT) return origInfo;

        if (strcmp(name, "longBarrel_idle_raise") == 0 && handle && strcmp(handle, "idle_low") == 0) {
            if (st == STANCE_LOW_READY && cantTrans && g_clips[CLIP_RIFLE_CANT_IDLE_LRC]) {
                return g_clips[CLIP_RIFLE_CANT_IDLE_LRC];
            }
            return pick_rifle_compressed_clip(st, CLIP_RIFLE_IDLE_HR, CLIP_RIFLE_IDLE_HP, CLIP_RIFLE_IDLE_LRC, origInfo);
        }
        if ((strcmp(name, "sbr_c_clamp_walk_usf") == 0 || strcmp(name, "longBarrel_walk") == 0) &&
            handle && strcmp(handle, "walk_low") == 0) {
            if (st == STANCE_LOW_READY && cantTrans && g_clips[CLIP_RIFLE_CANT_WALK_LRC]) {
                return g_clips[CLIP_RIFLE_CANT_WALK_LRC];
            }
            return pick_rifle_compressed_clip(st, CLIP_RIFLE_WALK_HR, CLIP_RIFLE_WALK_HP, CLIP_RIFLE_WALK_LRC, origInfo);
        }
        return origInfo;
    }

    /* Pistol (secondary; excludes pistol_shield_character_* automatically) */
    if (strncmp(name, "pistol_character_", 17) == 0) {
        const char* suf = name + 17;

        /* Pistol Tactical Sprint is independent of Low/High Ready stance,
         * but undercover/covert operators always keep the native sprint animation. */
        if (strcmp(suf, "sprint_f") == 0) {
            if (is_human_undercover(human) || !is_tac_sprint_active_for_human(human)) return origInfo;
            return g_clips[CLIP_PISTOL_TAC_SPRINT] ? g_clips[CLIP_PISTOL_TAC_SPRINT] : origInfo;
        }

        /* Layer 1: Pistol True Low Ready while Readied & NOT actively aiming at a target.
         * Strictly verify pistol animset (default unarmed/grenade/tool sets inherit
         * pistol_character_walk_aim_l/r for lower-body strafe blending and MUST stay native!). */
        if (is_human_using_pistol_animset(human)) {
            if (strcmp(suf, "idle_aim") == 0 || strcmp(suf, "idle_aim2") == 0) {
                if (!should_use_depressed_low_ready(human)) return origInfo;
                return g_clips[CLIP_PISTOL_LR_IDLE] ? g_clips[CLIP_PISTOL_LR_IDLE] : origInfo;
            }
            if (strcmp(suf, "walk_aim_f") == 0) {
                if (!should_use_depressed_low_ready(human)) return origInfo;
                return g_clips[CLIP_PISTOL_LR_WALK_F] ? g_clips[CLIP_PISTOL_LR_WALK_F] : origInfo;
            }
            if (strcmp(suf, "walk_aim_b") == 0) {
                if (!should_use_depressed_low_ready(human)) return origInfo;
                return g_clips[CLIP_PISTOL_LR_WALK_B] ? g_clips[CLIP_PISTOL_LR_WALK_B] : origInfo;
            }
            if (strcmp(suf, "walk_aim_l") == 0) {
                if (!should_use_depressed_low_ready(human)) return origInfo;
                return g_clips[CLIP_PISTOL_LR_WALK_L] ? g_clips[CLIP_PISTOL_LR_WALK_L] : origInfo;
            }
            if (strcmp(suf, "walk_aim_r") == 0) {
                if (!should_use_depressed_low_ready(human)) return origInfo;
                return g_clips[CLIP_PISTOL_LR_WALK_R] ? g_clips[CLIP_PISTOL_LR_WALK_R] : origInfo;
            }
        }

        /* Layer 2: Compressed / Guarded pistol stance + direct Pistol True Low Ready (-22 deg) transitions */
        int32_t st = get_effective_pistol_stance(human);
        if (strcmp(suf, "lower_weapon") == 0) {
            if (is_human_using_pistol_animset(human) && should_use_depressed_low_ready(human)) {
                return pick_pistol_trans_clip(st, CLIP_PISTOL_LR_LOWER_HR, CLIP_PISTOL_LR_LOWER_LRC,
                                              CLIP_PISTOL_LR_LOWER_LP, origInfo);
            }
            if (st == PISTOL_LOW_PORT) return origInfo;
            return pick_pistol_compressed_clip(st, CLIP_PISTOL_LOWER_HR, CLIP_PISTOL_LOWER_LRC, origInfo);
        }
        if (strcmp(suf, "raise_weapon") == 0) {
            if (is_human_using_pistol_animset(human) && should_use_depressed_low_ready(human)) {
                return pick_pistol_trans_clip(st, CLIP_PISTOL_LR_RAISE_HR, CLIP_PISTOL_LR_RAISE_LRC,
                                              CLIP_PISTOL_LR_RAISE_LP, origInfo);
            }
            if (st == PISTOL_LOW_PORT) return origInfo;
            return pick_pistol_compressed_clip(st, CLIP_PISTOL_RAISE_HR, CLIP_PISTOL_RAISE_LRC, origInfo);
        }
        if (st == PISTOL_LOW_PORT) return origInfo;

        if (strcmp(suf, "idle_low") == 0 || strncmp(suf, "idle_low_", 9) == 0) {
            return pick_pistol_compressed_clip(st, CLIP_PISTOL_IDLE_HR, CLIP_PISTOL_IDLE_LRC, origInfo);
        }
        if (strcmp(suf, "walk_low_f") == 0) {
            return pick_pistol_compressed_clip(st, CLIP_PISTOL_WALK_HR, CLIP_PISTOL_WALK_LRC, origInfo);
        }
        return origInfo;
    }

    return origInfo;
}

/* --- Hooks --- */

static int hook_set_anim_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* human = (void*)(uintptr_t)regs->rcx;
    const char* handle = (const char*)(uintptr_t)regs->rdx;
    if (g_ctxDepth < CTX_STACK_MAX) {
        g_ctxHumanStack[g_ctxDepth] = human;
        g_ctxHandleStack[g_ctxDepth] = handle;
    }
    ++g_ctxDepth;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_set_anim_post(DK2ML_Regs* regs, void* user) {
    (void)regs;
    (void)user;
    if (g_ctxDepth > 0) --g_ctxDepth;
}

static void* find_human_by_anim_mgr(const void* animMgr) {
    if (!animMgr || g_offEntityAnimMgr < 0) return NULL;
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gc) return NULL;
    for (int i = 0; i < g_unitCount; ++i) {
        void* h = pool_lookup_human(gc, g_units[i].entityId);
        if (!h) continue;
        const void* mgr = *(const void* const*)((const uint8_t*)h + g_offEntityAnimMgr);
        if (mgr == animMgr) return h;
    }
    return NULL;
}

static int hook_anim_mgr_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* human = NULL;
    const char* handle = NULL;
    if (g_ctxDepth > 0 && g_ctxDepth <= CTX_STACK_MAX) {
        human = g_ctxHumanStack[g_ctxDepth - 1];
        handle = g_ctxHandleStack[g_ctxDepth - 1];
    } else {
        /* Replay fallback: if CAnimationManager::PlayAnimation/GetAnimation is called
         * directly without SetPrimaryAnimation, match the owning friendly Human_Client. */
        human = find_human_by_anim_mgr((const void*)(uintptr_t)regs->rcx);
    }
    if (!human) return DK2ML_CALL_ORIGINAL;
    const void* orig = (const void*)(uintptr_t)regs->rdx;
    const void* repl = remap_anim_info(human, handle, orig);
    if (repl != orig) {
        regs->rdx = (uint64_t)(uintptr_t)repl;
    }
    return DK2ML_CALL_ORIGINAL;
}

/* --- Keep Ready Until Contact + Wall Barrel Auto-Fold hook on Human_Client::OnNewStateReceived --- */

static void replay_record_unit_event(TrackedUnit* u, const void* human, int32_t nowMs);

static int hook_on_new_state_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = 0;
    regs->scratch[1] = 0;
    regs->scratch[2] = 0;
    bool replaying = is_replay_active();
    bool replayDataActive = replaying && g_playHasData;
    bool masterOn = replayDataActive ? replay_header_master_enabled() : g_optMasterEnabled;
    if (!masterOn || !g_keepReadySymbolsOk || g_offStateEqpState < 0) return DK2ML_CALL_ORIGINAL;

    void* human = (void*)(uintptr_t)regs->rcx;
    uint8_t* state = (uint8_t*)(uintptr_t)regs->rdx;
    if (!human || !state || !is_friendly_human(human)) return DK2ML_CALL_ORIGINAL;

    TrackedUnit* u = find_or_track_unit(human);
    if (!u) return DK2ML_CALL_ORIGINAL;

    int32_t* pEqpState = (int32_t*)(state + g_offStateEqpState);
    int32_t origState = *pEqpState;
    int32_t now = get_game_time_ms();

    /* Detect replay rewind / restart and clear stale transition timers */
    if (now < u->lastGameTimeMs) {
        u->holdingGuarded = false;
        u->transUntilMs = 0;
        u->contactUntilMs = 0;
        u->isAimingAtTarget = false;
        u->aimHoldUntilMs = 0;
        u->isNonReadyState = false;
        u->isCrouched = false;
        u->wallBlocked = false;
        u->flaggingTeammate = false;
        u->teammateHoldUntilMs = 0;
        u->pendingAimRefresh = false;
        u->meleeInProgress = false;
        u->meleeFromReady = false;
        u->meleeFromDepLr = false;
        u->meleeFromCantLr = false;
        u->meleeCanted = false;
        u->meleePriStance = -1;
        u->lastMeleeEndMs = 0;
        u->reloadHoldUntilMs = 0;
        u->prevOrigEqpState = -1;
        u->lastStatePacketMs = now;
    }
    u->lastGameTimeMs = now;
    u->lastStatePacketMs = now;

    /* Detect active melee command (HUMAN_CMD_MELEE) BEFORE any equipment-state override!
     * ProcessCmdMeleeAttack calls InstantGuardEquippedWeapon(), so equippedItemState is
     * FIREARM_STATE_GUARDED while meleeing — latching here preserves the true pre-melee stance. */
    int32_t curCmd = (g_offStateCommand >= 0) ? *(const int32_t*)(state + g_offStateCommand) : -1;
    bool isMeleeCmd = (g_cmdMelee >= 0 && curCmd == g_cmdMelee);
    if (isMeleeCmd) {
        if (!u->meleeInProgress) {
            /* Latch effective primary stance BEFORE clearing flaggingTeammate, and query
             * depressed Low Ready / running clip BEFORE setting meleeInProgress = true! */
            int32_t entryPriStance = get_effective_primary_stance(human);
            bool isFirearmEqp = is_human_equipped_firearm(human);
            bool isRifleEqp = isFirearmEqp && !is_human_using_pistol_animset(human);
            bool cantActive = isRifleEqp && is_canted_aim_active_for_human(human) && !is_human_undercover(human);
            const char* curAnim = get_primary_running_anim_name(human);
            bool wasDepLrNow = isFirearmEqp && should_use_depressed_low_ready(human);
            bool justFinishedStrike = (get_effective_melee_style(human) == MELEE_STYLE_MUZZLE_STRIKE &&
                                       u->lastMeleeEndMs > 0 && (now - u->lastMeleeEndMs) <= 450);

            u->meleeInProgress = true;
            u->meleePriStance  = entryPriStance;
            if (replayDataActive) {
                int32_t mfl = -1;
                bool repDlr = false, repAim = false, repCnt = false;
                replay_lookup_state(u->entityId, now, NULL, NULL, NULL, NULL, NULL, NULL, &mfl, &repDlr, &repAim, NULL, &repCnt);
                if (mfl >= 0) {
                    u->meleeFromReady = ((mfl & 0x02) != 0);
                    if ((mfl & 0x20) != 0) {
                        u->meleeFromDepLr  = ((mfl & 0x04) != 0);
                        u->meleeFromCantLr = ((mfl & 0x08) != 0);
                        u->meleeCanted     = ((mfl & 0x10) != 0);
                    } else {
                        u->meleeCanted     = isRifleEqp && repCnt && !is_human_undercover(human);
                        u->meleeFromDepLr  = !u->meleeFromReady && repDlr && !repAim;
                        u->meleeFromCantLr = u->meleeFromDepLr && u->meleeCanted;
                    }
                } else {
                    uint8_t prevOvr = EQP_OVR_NONE;
                    replay_lookup_state(u->entityId, now > 60 ? now - 60 : 0, NULL, NULL, NULL, NULL, &prevOvr, NULL, NULL, &repDlr, &repAim, NULL, &repCnt);
                    u->meleeFromReady = !justFinishedStrike &&
                                        ((prevOvr != EQP_OVR_NONE) ||
                                         (u->prevOrigEqpState == g_eqpFirearmGuarded) ||
                                         u->holdingGuarded);
                    u->meleeCanted     = isRifleEqp && repCnt && !is_human_undercover(human);
                    u->meleeFromDepLr  = !u->meleeFromReady && repDlr && !repAim;
                    u->meleeFromCantLr = u->meleeFromDepLr && u->meleeCanted;
                }
            } else {
                bool directCtrl = is_dwc_active_for_human(human);
                bool keepReady  = is_keep_ready_active_for_human(human, u);
                bool aimOrder   = (!directCtrl) && ru_has_active_aim_order(u->entityId);
                bool wasRaisingFromReady = (!u->transToGuarded && now < u->transUntilMs);
                bool wasReadyUp = (keepReady && !directCtrl && !aimOrder &&
                                   (u->holdingGuarded || wasRaisingFromReady));
                bool wasWalkingGuarded = (!keepReady && !directCtrl && !aimOrder &&
                                          u->prevOrigEqpState == g_eqpFirearmGuarded);
                bool wasBlockedGuarded = (u->holdingGuarded || wasRaisingFromReady);
                u->meleeFromReady = !justFinishedStrike && (wasReadyUp || wasWalkingGuarded || wasBlockedGuarded);

                bool animIsCantLr   = (curAnim && strncmp(curAnim, "hr_rifle_cant_lr_", 17) == 0);
                bool animIsFlatLr   = (curAnim && strncmp(curAnim, "hr_rifle_lr_", 12) == 0);
                bool animIsPistolLr = (curAnim && strncmp(curAnim, "hr_pistol_lr_", 13) == 0);
                u->meleeCanted     = cantActive;
                u->meleeFromDepLr  = !u->meleeFromReady && !justFinishedStrike &&
                                     (animIsCantLr || animIsFlatLr || animIsPistolLr || wasDepLrNow);
                u->meleeFromCantLr = u->meleeFromDepLr && (animIsCantLr || cantActive);
            }
        }
        u->lastMeleeEndMs = now;
        u->holdingGuarded = false;
        u->transToGuarded = false;
        u->transUntilMs = 0;
        u->isNonReadyState = true;
        u->isAimingAtTarget = false;
        /* Keep combat follow-through grace alive past melee completion so Frame 20 chains at
         * 0.0 deg seam into Full Aim / Full Canted Aim before relaxing to True Low Ready! */
        u->aimHoldUntilMs = now + get_aim_hold_ms();
        u->wallBlocked = false;
        u->flaggingTeammate = false;
        u->teammateHoldUntilMs = 0;
        u->curEqpOvr = EQP_OVR_NONE;
        if (!replaying && !is_dwc_active_for_human(human)) {
            int32_t delayMs = (int32_t)lroundf(clamp_ready_delay(g_optReadyDelaySec) * 1000.0f);
            u->contactUntilMs = now + delayMs;
            replay_record_unit_event(u, human, now);
        }
        return DK2ML_CALL_ORIGINAL;
    }
    u->meleeInProgress = false;
    u->meleePriStance  = -1;

    /* Cache crouched flag even when holding a non-firearm so standing teammates behind us know */
    bool crouched  = (g_offStateCrouched  >= 0) && (*(state + g_offStateCrouched)  != 0);
    bool sprinting = (g_offStateSprinting >= 0) && (*(state + g_offStateSprinting) != 0);
    bool blindfire = (g_offStateBlindfire >= 0) && (*(state + g_offStateBlindfire) != 0);
    bool justFired = (g_offStateJustFired >= 0) && (*(state + g_offStateJustFired) != 0);
    u->isCrouched = crouched;

    /* eEquipmentState values 3..6 are overloaded across equipment classes (for GRENADE:
     * GUARDED / BEGINNING_THROW / THROW_RECOVERY / THROW_FINISHED; for EXPLOSIVE_CHARGE /
     * DYNAMIC_HAMMER / BOLT_CUTTER: PREPARING / DEPLOYED / HITTING / CUTTING).
     * Never intercept, override, or record firearm stance state for non-firearm equipment! */
    if (!is_state_equipped_firearm(human, state)) {
        u->prevOrigEqpState = -1;
        u->holdingGuarded = false;
        u->transToGuarded = false;
        u->transUntilMs = 0;
        u->isNonReadyState = true;
        u->isAimingAtTarget = false;
        u->aimHoldUntilMs = 0;
        u->wallBlocked = false;
        u->flaggingTeammate = false;
        u->teammateHoldUntilMs = 0;
        u->curEqpOvr = EQP_OVR_NONE;
        /* Unify post-throw / post-tool / post-breach return flow with post-reload:
         * settle smoothly into True Low Ready (or Canted LR) for postHoldMs when returning to firearm. */
        u->reloadHoldUntilMs = now + 550;
        if (!replaying && !is_dwc_active_for_human(human)) {
            int32_t delayMs = (int32_t)lroundf(clamp_ready_delay(g_optReadyDelaySec) * 1000.0f);
            int32_t postHoldMs = (delayMs > 1200) ? delayMs : 1200;
            if (u->contactUntilMs < now + postHoldMs) {
                u->contactUntilMs = now + postHoldMs;
            }
        }
        if (!replaying) replay_record_unit_event(u, human, now);
        return DK2ML_CALL_ORIGINAL;
    }
    u->prevOrigEqpState = origState;

    /* Immediately after a muzzle strike ends, all custom strike clips recover directly into
     * shouldered aiming pose (idle_aim or rifle_cant_idle). Suppress the server's phantom
     * GUARDED_TO_READIED (raiseweapon) caused by ProcessCmdMeleeAttack's
     * InstantGuardEquippedWeapon() and keep combat follow-through active so the trooper
     * flows at 0.0 deg seam straight into Aim / Canted Aim / Firing without snapping! */
    if (get_effective_melee_style(human) == MELEE_STYLE_MUZZLE_STRIKE &&
        u->lastMeleeEndMs > 0 && (now - u->lastMeleeEndMs) <= 450 &&
        origState == g_eqpFirearmGuardedToReadied) {
        u->holdingGuarded = false;
        u->transToGuarded = false;
        u->transUntilMs = 0;
        u->isNonReadyState = false;
        u->isAimingAtTarget = true;
        u->aimHoldUntilMs = now + get_aim_hold_ms();
        u->lastCantActive = is_canted_aim_active_for_human(human);
        u->curEqpOvr = EQP_OVR_NONE;
        if (!replaying) replay_record_unit_event(u, human, now);
        regs->scratch[0] = (uint64_t)(uintptr_t)pEqpState;
        regs->scratch[1] = (uint64_t)(uint32_t)origState;
        *pEqpState = g_eqpFirearmReadied;
        return DK2ML_CALL_ORIGINAL;
    }

    /* Only intercept firearm READIED / GUARDED_TO_READIED states (never touch reload, grenade, tool, etc.) */
    bool isReadied = (origState == g_eqpFirearmReadied || origState == g_eqpFirearmGuardedToReadied);
    bool isFiring  = (origState == g_eqpFirearmFiring  || origState == g_eqpFirearmReadiedToFiring);
    bool isGuarded = (origState == g_eqpFirearmGuarded || origState == g_eqpFirearmReadiedToGuarded);
    bool reloadingNow  = is_human_running_reload_anim(human) ||
                         is_human_running_special_action_anim(human) ||
                         (!isReadied && !isFiring && !isGuarded);
    bool crouchAnimNow = is_human_running_crouch_anim(human);
    bool directCtrl    = is_dwc_active_for_human(human);
    bool serverContact = is_server_human_in_contact(u->entityId);
    if (reloadingNow) {
        /* Hold off Keep Ready / wall-fold until reload + crouch-stand-up completely finish,
         * and hold True Low Ready (or Canted True Low Ready) for postHoldMs afterward. */
        u->reloadHoldUntilMs = now + 750;
        if (!replaying && !directCtrl) {
            int32_t delayMs = (int32_t)lroundf(clamp_ready_delay(g_optReadyDelaySec) * 1000.0f);
            int32_t postHoldMs = (delayMs > 1200) ? delayMs : 1200;
            if (u->contactUntilMs < now + postHoldMs) {
                u->contactUntilMs = now + postHoldMs;
            }
        }
        if (!isFiring && !justFired && !serverContact && !directCtrl) {
            u->aimHoldUntilMs = 0;
            u->isAimingAtTarget = false;
        }
    } else if ((crouched || crouchAnimNow) && now < u->reloadHoldUntilMs) {
        u->reloadHoldUntilMs = now + 450;
        if (!replaying && !directCtrl) {
            int32_t delayMs = (int32_t)lroundf(clamp_ready_delay(g_optReadyDelaySec) * 1000.0f);
            int32_t postHoldMs = (delayMs > 1200) ? delayMs : 1200;
            if (u->contactUntilMs < now + postHoldMs) {
                u->contactUntilMs = now + postHoldMs;
            }
        }
        if (!isFiring && !justFired && !serverContact && !directCtrl) {
            u->aimHoldUntilMs = 0;
            u->isAimingAtTarget = false;
        }
    }
    bool postReloadGrace = reloadingNow || (now < u->reloadHoldUntilMs) || crouchAnimNow;
    bool prevNonReady = u->isNonReadyState;
    u->isNonReadyState = crouched || crouchAnimNow || sprinting || blindfire || reloadingNow;

    /* If replaying a mission recorded with Ready Up v1.0+, replay the exact recorded
     * equipment state override (frame-accurate even across slow-mo, pause, and scrubbing!). */
    if (replayDataActive) {
        uint8_t ovr = EQP_OVR_NONE;
        bool repAim = false;
        bool repFlg = false;
        bool repCnt = false;
        replay_lookup_state(u->entityId, now, NULL, NULL, NULL, NULL, &ovr, NULL, NULL, NULL, &repAim, &repFlg, &repCnt);
        u->flaggingTeammate = repFlg;
        if (u->isAimingAtTarget != repAim || u->lastCantActive != repCnt) {
            bool cantChanged = (u->lastCantActive != repCnt);
            u->isAimingAtTarget = repAim;
            u->lastCantActive = repCnt;
            if (!u->isNonReadyState && (!isGuarded || cantChanged)) {
                regs->scratch[2] = (uint64_t)(uintptr_t)human;
            }
        }
        if (ovr != EQP_OVR_NONE) {
            if (isReadied) {
                int32_t desired = g_eqpFirearmGuarded;
                if (ovr == EQP_OVR_READIED_TO_GUARDED) desired = g_eqpFirearmReadiedToGuarded;
                else if (ovr == EQP_OVR_GUARDED_TO_READIED) desired = g_eqpFirearmGuardedToReadied;
                regs->scratch[0] = (uint64_t)(uintptr_t)pEqpState;
                regs->scratch[1] = (uint64_t)(uint32_t)origState;
                *pEqpState = desired;
            }
        }
        return DK2ML_CALL_ORIGINAL;
    }

    /* Layer 1: Track active target-aiming (acquiring/firing at shoot target, DWC, or Look-At if enabled).
     * Runs independently of Keep Ready and works identically on SP, Co-op Host, and Co-op Guest! */
    {
        bool lookAtAim = g_optLookAtRaisesAim && !directCtrl && ru_has_active_aim_order(u->entityId);
        bool rawTargetAim = isFiring || justFired || serverContact || directCtrl || lookAtAim;
        if (rawTargetAim) {
            u->aimHoldUntilMs = now + get_aim_hold_ms();
        }
        bool newAiming = (!u->isNonReadyState) && (rawTargetAim || (now < u->aimHoldUntilMs));
        bool nowCant = is_canted_aim_active_for_human(human);
        if (newAiming != u->isAimingAtTarget || nowCant != u->lastCantActive) {
            bool cantChanged = (nowCant != u->lastCantActive);
            u->isAimingAtTarget = newAiming;
            u->lastCantActive = nowCant;
            if (!u->isNonReadyState && (!isGuarded || cantChanged)) {
                regs->scratch[2] = (uint64_t)(uintptr_t)human;
            }
        } else if (!u->isNonReadyState && isReadied && (prevNonReady || (now < u->reloadHoldUntilMs))) {
            /* Right after reload/crouch-up finishes, settle directly into True Low Ready
             * (or Canted True Low Ready) instead of pausing in flat native idle_aim. */
            regs->scratch[2] = (uint64_t)(uintptr_t)human;
        }
    }

    /* Teammate-flagging detection (harmonizes with Rake5000's RGO / Friendly Fire Prevention):
     * - When already GUARDED (e.g. FFP lowered weapon for a teammate in the firing lane),
     *   update flaggingTeammate even during contact so Low Port/Low Ready upgrades to High Ready.
     * - When READIED, only trigger High Ready when not actively engaging/firing or under DWC
     *   (never interferes with FFP's over-the-shoulder safe-zone shooting!). */
    if (u->isNonReadyState || is_human_undercover(human) || directCtrl) {
        u->flaggingTeammate = false;
        u->teammateHoldUntilMs = 0;
    } else if (g_offStateAimDir >= 0) {
        bool allowCheck = isGuarded || (!isFiring && !justFired && !serverContact);
        bool rawFlag = allowCheck &&
            is_flagging_teammate_dir(human, u->entityId,
                                     (const Vec3*)(state + g_offStateAimDir),
                                     u->flaggingTeammate);
        if (rawFlag) {
            u->teammateHoldUntilMs = now + TEAMMATE_FLAG_HOLD_MS;
        }
        bool newFlag = allowCheck && (rawFlag || (now < u->teammateHoldUntilMs));
        if (newFlag != u->flaggingTeammate) {
            u->flaggingTeammate = newFlag;
            if (isGuarded) {
                regs->scratch[2] = (uint64_t)(uintptr_t)human;
            }
        }
    }

    if (crouched || sprinting || blindfire || postReloadGrace) {
        u->holdingGuarded = false;
        u->wallBlocked = false;
        u->transUntilMs = 0;
        u->curEqpOvr = EQP_OVR_NONE;
        if (!replaying) replay_record_unit_event(u, human, now);
        return DK2ML_CALL_ORIGINAL;
    }

    /* 1. Wall-barrel auto-fold OR Teammate-flagging High Ready (short-circuit isReadied first!) */
    bool wallBlocked = isReadied && (!isFiring && !justFired) && is_barrel_blocked_by_wall(human, state, u->entityId);
    u->wallBlocked = wallBlocked;
    bool teammateBlocked = isReadied && (!isFiring && !justFired && !serverContact && !directCtrl) && u->flaggingTeammate;
    if (wallBlocked || teammateBlocked) {
        int32_t desired = g_eqpFirearmGuarded;
        uint8_t ovr = EQP_OVR_GUARDED;
        if (!u->holdingGuarded) {
            u->holdingGuarded = true;
            u->transToGuarded = true;
            u->transUntilMs = now + get_transition_ms();
            desired = g_eqpFirearmReadiedToGuarded;
            ovr = EQP_OVR_READIED_TO_GUARDED;
        } else if (u->transToGuarded && now < u->transUntilMs) {
            desired = g_eqpFirearmReadiedToGuarded;
            ovr = EQP_OVR_READIED_TO_GUARDED;
        }
        u->curEqpOvr = ovr;
        if (!replaying) replay_record_unit_event(u, human, now);
        regs->scratch[0] = (uint64_t)(uintptr_t)pEqpState;
        regs->scratch[1] = (uint64_t)(uint32_t)origState;
        *pEqpState = desired;
        return DK2ML_CALL_ORIGINAL;
    }

    /* 2. Keep Ready Until Contact */
    if (!is_keep_ready_active_for_human(human, u)) {
        if (!isReadied && !isGuarded) {
            /* Reloading, firing, swapping, or using a grenade/tool exits Ready pose cleanly. */
            u->holdingGuarded = false;
            u->transToGuarded = false;
            u->transUntilMs = 0;
            u->curEqpOvr = EQP_OVR_NONE;
            if (!replaying) replay_record_unit_event(u, human, now);
            return DK2ML_CALL_ORIGINAL;
        }
        if (u->holdingGuarded && isReadied) {
            /* Smoothly raise back out after clearing wall */
            u->holdingGuarded = false;
            u->transToGuarded = false;
            u->transUntilMs = now + get_transition_ms();
        }
        if (!isFiring && !justFired && isReadied && !u->transToGuarded && now < u->transUntilMs) {
            u->curEqpOvr = EQP_OVR_GUARDED_TO_READIED;
            if (!replaying) replay_record_unit_event(u, human, now);
            regs->scratch[0] = (uint64_t)(uintptr_t)pEqpState;
            regs->scratch[1] = (uint64_t)(uint32_t)origState;
            *pEqpState = g_eqpFirearmGuardedToReadied;
        } else {
            u->curEqpOvr = EQP_OVR_NONE;
            if (!replaying) replay_record_unit_event(u, human, now);
        }
        return DK2ML_CALL_ORIGINAL;
    }

    if (isGuarded) {
        u->holdingGuarded = true;
        u->transToGuarded = false;
        u->transUntilMs = 0;
        u->curEqpOvr = EQP_OVR_NONE;
        if (!replaying) replay_record_unit_event(u, human, now);
        return DK2ML_CALL_ORIGINAL;
    }

    bool aimOrder   = (!directCtrl) && ru_has_active_aim_order(u->entityId);
    bool inContact  = directCtrl
        ? false
        : (isFiring || justFired || serverContact || aimOrder);
    if (directCtrl) {
        u->contactUntilMs = 0;
    }
    if (inContact) {
        int32_t delayMs = (int32_t)lroundf(clamp_ready_delay(g_optReadyDelaySec) * 1000.0f);
        u->contactUntilMs = now + delayMs;
        if (!isReadied) {
            u->holdingGuarded = false;
            u->transToGuarded = false;
            u->transUntilMs = 0;
            u->curEqpOvr = EQP_OVR_NONE;
            if (!replaying) replay_record_unit_event(u, human, now);
            return DK2ML_CALL_ORIGINAL;
        }
        if (u->holdingGuarded) {
            /* Smoothly raise from Ready -> Shooting! */
            u->holdingGuarded = false;
            u->transToGuarded = false;
            u->transUntilMs = now + get_transition_ms();
        }
        if (!isFiring && !justFired && isReadied && !u->transToGuarded && now < u->transUntilMs) {
            u->curEqpOvr = EQP_OVR_GUARDED_TO_READIED;
            if (!replaying) replay_record_unit_event(u, human, now);
            regs->scratch[0] = (uint64_t)(uintptr_t)pEqpState;
            regs->scratch[1] = (uint64_t)(uint32_t)origState;
            *pEqpState = g_eqpFirearmGuardedToReadied;
        } else {
            u->curEqpOvr = EQP_OVR_NONE;
            if (!replaying) replay_record_unit_event(u, human, now);
        }
        return DK2ML_CALL_ORIGINAL;
    }

    if (!isReadied) {
        u->holdingGuarded = false;
        u->transToGuarded = false;
        u->transUntilMs = 0;
        u->curEqpOvr = EQP_OVR_NONE;
        if (!replaying) replay_record_unit_event(u, human, now);
        return DK2ML_CALL_ORIGINAL;
    }

    if (now < u->contactUntilMs) {
        u->curEqpOvr = EQP_OVR_NONE;
        if (!replaying) replay_record_unit_event(u, human, now);
        return DK2ML_CALL_ORIGINAL;
    }

    /* No contact & grace expired: smoothly lower to Ready, then hold GUARDED until contact! */
    int32_t desired = g_eqpFirearmGuarded;
    uint8_t ovr = EQP_OVR_GUARDED;
    if (!u->holdingGuarded) {
        u->holdingGuarded = true;
        u->transToGuarded = true;
        u->transUntilMs = now + get_transition_ms();
        desired = g_eqpFirearmReadiedToGuarded;
        ovr = EQP_OVR_READIED_TO_GUARDED;
    } else if (u->transToGuarded && now < u->transUntilMs) {
        desired = g_eqpFirearmReadiedToGuarded;
        ovr = EQP_OVR_READIED_TO_GUARDED;
    }

    u->curEqpOvr = ovr;
    if (!replaying) replay_record_unit_event(u, human, now);
    regs->scratch[0] = (uint64_t)(uintptr_t)pEqpState;
    regs->scratch[1] = (uint64_t)(uint32_t)origState;
    *pEqpState = desired;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_on_new_state_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    if (regs->scratch[0] != 0) {
        int32_t* pEqpState = (int32_t*)(uintptr_t)regs->scratch[0];
        *pEqpState = (int32_t)(uint32_t)regs->scratch[1];
    }
    if (regs->scratch[2] != 0) {
        void* human = (void*)(uintptr_t)regs->scratch[2];
        refresh_unit_pose_if_ready(human);
    }
}

/* --- Slung multi-part weapon attachment repair (fixes vest/belt attachSlot ordering bug) --- */

/* Well-seated left-chest rifle_hang Matrix3x4 from FOG LV119_03 (lv119_3_kit.khm).
 * Normalizes vests whose rifle_hang helper was authored flipped 180 deg around X
 * (matLocal[10] > 0 && matLocal[5] < 0, e.g. FOG_JPC_01/04, FCPC_1/2, LV119_2, PICO_1/3, SBS)
 * so slung rifles seat cleanly on the left side instead of awkwardly hanging front-center. */
static const float k_wellSeatedRifleHangMatLocal[12] = {
    -0.986022f, +0.163224f, -0.033438f, +0.033550f,
    +0.165551f, +0.982435f, -0.086102f, -0.068187f,
    +0.018797f, -0.090434f, -0.995725f, -0.256762f
};

static bool normalize_flipped_rifle_hang(uint8_t* skeleton) {
    if (!skeleton || g_szSkeletonNode == 0 || g_offSkelAttachments < 0 ||
        g_offListSkelData < 0 || g_offListSkelCount < 0 ||
        g_offNodeMatLocal < 0 || g_offNodeName < 0 || g_offStaticStrBuf < 0) {
        return false;
    }
    int32_t attCount = *(const int32_t*)(skeleton + g_offSkelAttachments + g_offListSkelCount);
    uint8_t* attData = *(uint8_t* const*)(skeleton + g_offSkelAttachments + g_offListSkelData);
    if (!attData || attCount <= 0 || attCount > 512) return false;

    bool changed = false;
    for (int32_t i = 0; i < attCount; ++i) {
        uint8_t* node = attData + (size_t)i * g_szSkeletonNode;
        const char* name = (const char*)(node + g_offNodeName + g_offStaticStrBuf);
        if ((name[0] != 'r' && name[0] != 'R') || _stricmp(name, "rifle_hang") != 0) continue;

        float* matLocal = (float*)(node + g_offNodeMatLocal);
        if (matLocal[10] > 0.0f && matLocal[5] < 0.0f) {
            memcpy(matLocal, k_wellSeatedRifleHangMatLocal, sizeof(k_wellSeatedRifleHangMatLocal));
            changed = true;
        }
    }
    return changed;
}

static void propagate_out_of_order_attachments(uint8_t* skeleton, bool forcePropagate) {
    if (!g_topoFixReady || !skeleton || !g_callMat34Mul || g_szSkeletonNode == 0) return;
    int32_t attCount = *(const int32_t*)(skeleton + g_offSkelAttachments + g_offListSkelCount);
    uint8_t* attData = *(uint8_t* const*)(skeleton + g_offSkelAttachments + g_offListSkelData);
    if (!attData || attCount <= 0 || attCount > 512) return;

    bool needsFix = forcePropagate;
    if (!needsFix && attCount > 1) {
        const uintptr_t endAddr = (uintptr_t)attData + (uintptr_t)attCount * (uintptr_t)g_szSkeletonNode;
        /* Fast path: scan for any attachment whose parent lies at a higher index in lAttachments */
        for (int32_t i = 0; i < attCount; ++i) {
            uint8_t* node = attData + (size_t)i * g_szSkeletonNode;
            uintptr_t par = *(const uintptr_t*)(node + g_offNodeParentPtr);
            if (par > (uintptr_t)node && par < endAddr) {
                needsFix = true;
                break;
            }
        }
    }
    if (!needsFix) return;

    /* Up to 4 forward passes resolve deep multi-hop parent chains (e.g. riser->mount->arm->magnifier) with zero lag */
    for (int pass = 0; pass < 4; ++pass) {
        for (int32_t i = 0; i < attCount; ++i) {
            uint8_t* node = attData + (size_t)i * g_szSkeletonNode;
            uint8_t* par  = *(uint8_t* const*)(node + g_offNodeParentPtr);
            if (!par) continue;
            g_callMat34Mul(par + g_offNodeMatGlobal,
                           node + g_offNodeMatLocal,
                           node + g_offNodeMatGlobal);
        }
    }
}

static bool attachment_is_ancestor(const uint8_t* attData, int32_t attCount, int32_t numBones,
                                   int32_t maybeAncId, int32_t childId) {
    int32_t cur = childId;
    for (int step = 0; step < 32 && cur >= numBones; ++step) {
        if (cur == maybeAncId) return true;
        int32_t idx = cur - numBones;
        if (idx < 0 || idx >= attCount) break;
        const uint8_t* node = attData + (size_t)idx * g_szSkeletonNode;
        cur = *(const int32_t*)(node + g_offNodeParentId);
    }
    return false;
}

static void repair_orphaned_attachments(void* human) {
    if (!g_attachFixReady || !human || !g_ppRenderer) return;
    uint8_t* renderer = (uint8_t*)(*g_ppRenderer);
    if (!renderer) return;

    uint8_t* animMgr = *(uint8_t* const*)((uint8_t*)human + g_offEntityAnimMgr);
    if (!animMgr) return;
    uint8_t* skeleton = animMgr + g_offAnimMgrSkeleton;

    int32_t numBones = *(const int32_t*)(skeleton + g_offSkelNumNodes);
    if (numBones < 0 || numBones > 128) return;

    uint32_t* roIds = *(uint32_t* const*)((uint8_t*)human + g_offEntityRenderObjs + g_offListU32Data);
    int32_t   roCnt = *(const int32_t*)((uint8_t*)human + g_offEntityRenderObjs + g_offListU32Count);
    if (!roIds || roCnt <= 0 || roCnt > 256) return;

    uint8_t* poolData = *(uint8_t* const*)(renderer + g_offRendererRoPool + g_offListRoData);
    int32_t  poolCnt  = *(const int32_t*)(renderer + g_offRendererRoPool + g_offListRoCount);
    if (!poolData || poolCnt <= 0) return;

    /* Pass A: iteratively resolve deep multi-level attachments left at attachToNode == -1 after Pass 2 */
    if (g_callAddAttachmentToSkeleton && g_offRoTemplate >= 0 && g_offRoTmplAttachSlot >= 0) {
        for (int iter = 0; iter < 4; ++iter) {
            int resolved = 0;
            for (int32_t i = 0; i < roCnt; ++i) {
                uint32_t roIdx = roIds[i];
                if ((int32_t)roIdx < 0 || (int32_t)roIdx >= poolCnt) continue;
                uint8_t* ro = poolData + (size_t)roIdx * g_szRenderObject;
                int32_t attachNode = *(const int32_t*)(ro + g_offRoAttachToNode);
                if (attachNode != -1) continue;
                const uint8_t* tmpl = *(const uint8_t* const*)(ro + g_offRoTemplate);
                if (!tmpl) continue;
                const char* slot = (const char*)(tmpl + g_offRoTmplAttachSlot);
                if (slot[0] == '\0') continue;
                g_callAddAttachmentToSkeleton(roIdx, skeleton);
                if (*(const int32_t*)(ro + g_offRoAttachToNode) != -1) {
                    ++resolved;
                }
            }
            if (resolved == 0) break;
        }
    }

    /* Pass B: re-parent orphaned Copy #1 weapon/gear root nodes left at dummyRoot (-1).
     * When SetInventory Pass 1 processes PrimaryWeapon/Support slots before the Vest/Belt
     * slot adds rifle_hang / slap_attach / gl_attach / shotgun_attach / holster_attach,
     * DK2 appends Copy #1 of the weapon root + child sockets under dummyRoot (0,0,0 at feet).
     * Pass 2 then moves only ro[0]->attachToNode to the vest, leaving child meshes (upper
     * receiver, suppressor, optic, laser) stranded on Copy #1 at the operator's boots. */
    int32_t attCount = *(const int32_t*)(skeleton + g_offSkelAttachments + g_offListSkelCount);
    uint8_t* attData = *(uint8_t* const*)(skeleton + g_offSkelAttachments + g_offListSkelData);
    if (!attData || attCount <= 0 || attCount > 512) return;

    int fixed = 0;
    for (int32_t i = 0; i < roCnt; ++i) {
        uint32_t roIdx = roIds[i];
        if ((int32_t)roIdx < 0 || (int32_t)roIdx >= poolCnt) continue;
        uint8_t* ro = poolData + (size_t)roIdx * g_szRenderObject;
        int32_t attachNode = *(const int32_t*)(ro + g_offRoAttachToNode);
        if (attachNode < 0) continue;

        int32_t nodeId = g_callGetSkelNodeForRo(roIdx, skeleton);
        if (nodeId < numBones) continue;
        int32_t attIdx = nodeId - numBones;
        if (attIdx < 0 || attIdx >= attCount) continue;

        uint8_t* node = attData + (size_t)attIdx * g_szSkeletonNode;
        int32_t parentBoneId = *(const int32_t*)(node + g_offNodeParentId);
        if (parentBoneId == -1 && nodeId != attachNode &&
            !attachment_is_ancestor(attData, attCount, numBones, nodeId, attachNode)) {
            g_callChangeParentForNode(skeleton, nodeId, attachNode);
            ++fixed;
        }
    }

    /* Pass C: normalize flipped front-center rifle_hang sockets to well-seated left-chest orientation */
    bool slingNormalized = normalize_flipped_rifle_hang(skeleton);

    if (fixed > 0 || slingNormalized) {
        propagate_out_of_order_attachments(skeleton, slingNormalized);
    }
}

static int hook_set_inventory_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = regs->rcx;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_set_inventory_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* human = (void*)(uintptr_t)regs->scratch[0];
    if (human) {
        repair_orphaned_attachments(human);
    }
}

static int hook_update_transforms_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = regs->rcx;
    regs->scratch[1] = regs->rdx;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_update_transforms_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    if ((int32_t)(uint32_t)regs->scratch[1] != -1) return;
    uint8_t* animMgr = (uint8_t*)(uintptr_t)regs->scratch[0];
    if (!animMgr) return;
    uint8_t* skeleton = animMgr + g_offAnimMgrSkeleton;
    bool slingNormalized = normalize_flipped_rifle_hang(skeleton);
    propagate_out_of_order_attachments(skeleton, slingNormalized);
}

/* --- Co-op bidirectional sync: broadcast owned units & receive partner units --- */

static void coop_sync_broadcast_owned(void* gameClient, bool forceAll) {
    if (!coop_is_multiplayer() || !gameClient) return;
    uint32_t now = GetTickCount();
    bool periodic = (now - g_coopLastSyncScanTick) >= 1500u;
    if (!forceAll && !g_coopForceBroadcast && !periodic) return;
    g_coopLastSyncScanTick = now;

    bool sendAll = forceAll || g_coopForceBroadcast;
    g_coopForceBroadcast = false;

    for (int i = 0; i < g_unitCount; ++i) {
        TrackedUnit* u = &g_units[i];
        void* h = pool_lookup_human(gameClient, u->entityId);
        if (!h || !is_friendly_human(h) || !can_local_control(h)) continue;

        int32_t pri = get_effective_primary_stance(h);
        int32_t pis = get_effective_pistol_stance(h);
        int32_t kr  = is_keep_ready_active(u) ? 1 : 0;
        int32_t ts  = is_tac_sprint_active_local(u) ? 1 : 0;
        int32_t ms  = get_effective_melee_style_local(u);
        int32_t dlr = (g_optMasterEnabled && g_optDepressedLowReady) ? 1 : 0;
        int32_t thr = (g_optMasterEnabled && g_optTeammateHighReady) ? 1 : 0;
        int32_t ca  = get_effective_cant_mode_local(u);
        int32_t cp  = g_optCantPriority;

        if (!sendAll &&
            u->lastSentPrimary == pri &&
            u->lastSentPistol == pis &&
            u->lastSentKeepReady == kr &&
            u->lastSentTacSprint == ts &&
            u->lastSentMeleeStyle == ms &&
            u->lastSentDepressedLr == dlr &&
            u->lastSentTeammateHr == thr &&
            u->lastSentCantMode == ca &&
            u->lastSentCantPriority == cp) {
            continue;
        }

        char msg[COOP_MSG_LEN];
        snprintf(msg, sizeof(msg), "\x01HS%u,%d,%d,%d,%d,%d,%d,%d,%d,%d",
                 u->entityId, (int)pri, (int)pis, (int)kr, (int)ts, (int)ms, (int)dlr, (int)thr, (int)ca, (int)cp);
        coop_queue_msg(msg);
        u->lastSentPrimary      = pri;
        u->lastSentPistol       = pis;
        u->lastSentKeepReady    = kr;
        u->lastSentTacSprint    = ts;
        u->lastSentMeleeStyle   = ms;
        u->lastSentDepressedLr  = dlr;
        u->lastSentTeammateHr   = thr;
        u->lastSentCantMode     = ca;
        u->lastSentCantPriority = cp;
    }
}

static void coop_handle_packet(const char* pkt) {
    if (!pkt || pkt[0] != '\x01' || pkt[1] != 'H' || pkt[2] != 'S') return;
    unsigned int eid = 0;
    int pri = 0, pis = 0, kr = 0, ts = 0, ms = g_optMeleeStyle;
    int dlr = g_optDepressedLowReady ? 1 : 0;
    int thr = g_optTeammateHighReady ? 1 : 0;
    int ca  = g_optGlobalCantMode;
    int cp  = g_optCantPriority;
    int n = sscanf(pkt + 3, "%u,%d,%d,%d,%d,%d,%d,%d,%d,%d", &eid, &pri, &pis, &kr, &ts, &ms, &dlr, &thr, &ca, &cp);
    if (n < 4) return;
    if (n < 5) ts = 0;
    if (n < 6) ms = g_optMeleeStyle;
    if (n < 7) dlr = g_optDepressedLowReady ? 1 : 0;
    if (n < 8) thr = g_optTeammateHighReady ? 1 : 0;
    if (n < 9) ca  = g_optGlobalCantMode;
    if (n < 10) cp = g_optCantPriority;
    if (eid == 0 || eid >= ENTITY_POOL_CAP) return;
    if (pri < 0 || pri > STANCE_LOW_READY) pri = STANCE_LOW_PORT;
    if (pis < 0 || pis > PISTOL_LOW_READY) pis = PISTOL_LOW_PORT;
    if (ms < 0 || ms > 1)                  ms  = MELEE_STYLE_VANILLA;
    if (ca < CANT_OFF || ca > CANT_ON)     ca  = CANT_OFF;
    if (cp < 0 || cp > 1)                  cp  = 0;

    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gc) return;
    void* h = pool_lookup_human(gc, (uint32_t)eid);
    if (!h || !is_friendly_human(h)) return;
    /* Ignore our own echoed packets */
    if (can_local_control(h)) return;

    TrackedUnit* u = find_or_track_unit(h);
    if (!u) return;

    bool krBool  = (kr != 0);
    bool tsBool  = (ts != 0);
    bool dlrBool = (dlr != 0);
    bool thrBool = (thr != 0);
    bool changed = (!u->isRemoteSynced || u->remotePrimary != pri || u->remotePistol != pis ||
                    u->remoteKeepReady != krBool || u->remoteTacSprint != tsBool ||
                    u->remoteMeleeStyle != ms || u->remoteDepressedLr != dlrBool ||
                    u->remoteTeammateHr != thrBool || u->remoteCantMode != ca ||
                    u->remoteCantPriority != cp);
    u->isRemoteSynced     = true;
    u->remotePrimary      = pri;
    u->remotePistol       = pis;
    u->remoteKeepReady    = krBool;
    u->remoteTacSprint    = tsBool;
    u->remoteMeleeStyle   = ms;
    u->remoteDepressedLr  = dlrBool;
    u->remoteTeammateHr   = thrBool;
    u->remoteCantMode     = ca;
    u->remoteCantPriority = cp;

    if (changed) {
        refresh_unit_pose_if_ready(h);
        if (!is_replay_active()) {
            replay_record_unit_event(u, h, get_game_time_ms());
        }
    }
}

static int hook_net_process_command_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gc = (void*)(uintptr_t)regs->rcx;
    regs->scratch[0] = (uintptr_t)gc;
    if (gc && g_offGameClientNumChatMsgs >= 0) {
        regs->scratch[1] = (uint64_t)(*(const int32_t*)((const uint8_t*)gc + g_offGameClientNumChatMsgs));
    } else {
        regs->scratch[1] = 0;
    }
    return DK2ML_CALL_ORIGINAL;
}

static void hook_net_process_command_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gc = (void*)(uintptr_t)regs->scratch[0];
    if (!gc || g_offGameClientChatMsgs < 0 || g_offGameClientNumChatMsgs < 0 ||
        g_offChatMsgTxt < 0 || g_szChatMsg == 0) return;

    int32_t prevNum = (int32_t)regs->scratch[1];
    int32_t* pNum = (int32_t*)((uint8_t*)gc + g_offGameClientNumChatMsgs);
    int32_t curNum = *pNum;
    if (curNum <= 0 || curNum > 32 || curNum < prevNum) return;

    uint8_t* msgs = (uint8_t*)gc + g_offGameClientChatMsgs;
    int32_t idx = curNum - 1;
    const char* txt = (const char*)(msgs + (size_t)idx * g_szChatMsg + g_offChatMsgTxt);
    if (txt && txt[0]) {
        const char* p = strstr(txt, "\x01HS");
        if (p) {
            coop_handle_packet(p);
            /* Swallow our silent sync packet so it never appears in the chat HUD */
            *pNum = curNum - 1;
        }
    }
}

/* --- Selected trooper helper --- */

static void* get_selected_friendly_human(void) {
    void* h = NULL;
    if (g_ppGameInput && *g_ppGameInput && g_fnGetSelectedHuman) {
        h = g_fnGetSelectedHuman(*g_ppGameInput);
    }
    if (!h && g_ppSelectedHuman) {
        h = *g_ppSelectedHuman;
    }
    if (!h) return NULL;
    if (g_ppHumanClientType && *g_ppHumanClientType && entity_get_type(h) != *g_ppHumanClientType) {
        return NULL;
    }
    if (!is_friendly_human(h)) return NULL;
    return h;
}

static const char* stance_short_name(int32_t st) {
    switch (st) {
        case STANCE_INHERIT:    return "Global";
        case STANCE_LOW_PORT:   return "Low Port";
        case STANCE_HIGH_READY: return "High Ready";
        case STANCE_HIGH_PORT:  return "High Port";
        case STANCE_LOW_READY:  return "Low Ready";
        default:                return "Global";
    }
}

static int32_t next_primary_stance_in_cycle(int32_t cur) {
    /* Cycle order: High Ready -> High Port -> Low Ready -> Low Port -> High Ready */
    if (cur == STANCE_HIGH_READY) return STANCE_HIGH_PORT;
    if (cur == STANCE_HIGH_PORT)  return STANCE_LOW_READY;
    if (cur == STANCE_LOW_READY)  return STANCE_LOW_PORT;
    return STANCE_HIGH_READY;
}

static void cycle_selected_unit_stance(void) {
    void* sel = get_selected_friendly_human();
    if (!sel) {
        set_status("Select a friendly trooper first.");
        return;
    }
    TrackedUnit* u = find_or_track_unit(sel);
    if (!u) return;

    int32_t curEff = (u->stance != STANCE_INHERIT) ? u->stance : (int32_t)g_optGlobalPrimary;
    u->stance = next_primary_stance_in_cycle(curEff);
    save_unit_stance_ini(u->humanId, u->stance);
    refresh_unit_pose_if_ready(sel);
    g_coopForceBroadcast = true;

    char fb[32], buf[96];
    snprintf(buf, sizeof(buf), "%s -> %s", unit_display_name(u, fb, sizeof(fb)), stance_short_name(u->stance));
    set_status(buf);
}

static const char* cant_short_label(int32_t mode) {
    if (mode == CANT_INHERIT) return "Global";
    if (mode == CANT_AUTO)    return "Auto";
    if (mode == CANT_ON)      return "Always On";
    return "Off";
}

static void set_all_units_cant_aim(bool enable) {
    g_optGlobalCantMode = enable ? CANT_ON : CANT_OFF;
    save_settings();
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (gc) {
        scan_friendly_units_from_pool(gc);
        for (int i = 0; i < g_unitCount; ++i) {
            g_units[i].cantAimMode = CANT_INHERIT;
            save_unit_cant_aim_ini(g_units[i].humanId, CANT_INHERIT);
            void* h = pool_lookup_human(gc, g_units[i].entityId);
            if (h && is_friendly_human(h) && can_local_control(h)) {
                refresh_unit_pose_if_ready(h);
                replay_record_unit_event(&g_units[i], h, get_game_time_ms());
            }
        }
    }
    g_coopForceBroadcast = true;
    set_status(enable ? "Canted Aim: ALL ALWAYS ON" : "Canted Aim: ALL OFF");
}

static void toggle_all_units_cant_aim_hotkey(void) {
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (gc) scan_friendly_units_from_pool(gc);
    bool anyOff = false;
    int ownedLive = 0;
    for (int i = 0; i < g_unitCount; ++i) {
        void* h = gc ? pool_lookup_human(gc, g_units[i].entityId) : NULL;
        if (!h || !is_friendly_human(h) || !is_human_alive(h) || !can_local_control(h)) continue;
        ownedLive++;
        if (get_effective_cant_mode_local(&g_units[i]) != CANT_ON) {
            anyOff = true;
        }
    }
    bool nextOn = (ownedLive > 0) ? anyOff : (g_optGlobalCantMode != CANT_ON);
    set_all_units_cant_aim(nextOn);
}

static void toggle_cant_aim_hotkey(void) {
    void* sel = get_selected_friendly_human();
    if (!sel) {
        set_status("Select a friendly trooper first.");
        return;
    }
    TrackedUnit* u = find_or_track_unit(sel);
    if (!u) return;
    bool curOn = is_canted_aim_active_for_human(sel);
    int32_t next = curOn ? CANT_OFF : CANT_ON;
    u->cantAimMode = next;
    u->lastCantActive = (next == CANT_ON);
    save_unit_cant_aim_ini(u->humanId, u->cantAimMode);
    refresh_unit_pose_if_ready(sel);
    replay_record_unit_event(u, sel, get_game_time_ms());
    g_coopForceBroadcast = true;

    char fb[32], buf[96];
    snprintf(buf, sizeof(buf), "%s Canted Aim -> %s", unit_display_name(u, fb, sizeof(fb)), next == CANT_ON ? "ALWAYS ON" : "OFF");
    set_status(buf);
}

static void cycle_global_stance(void) {
    int next = (int)next_primary_stance_in_cycle((int32_t)g_optGlobalPrimary);
    g_optGlobalPrimary = next;
    save_settings();
    g_coopForceBroadcast = true;
    refresh_all_tracked_units();

    int overridden = 0;
    for (int i = 0; i < g_unitCount; ++i) {
        if (g_units[i].stance != STANCE_INHERIT) ++overridden;
    }
    char buf[96];
    if (overridden > 0) {
        snprintf(buf, sizeof(buf), "Global -> %s (%d unit override%s kept)",
                 stance_short_name(next), overridden, overridden == 1 ? "" : "s");
    } else {
        snprintf(buf, sizeof(buf), "Global -> %s", stance_short_name(next));
    }
    set_status(buf);
}

static void set_all_units_keep_ready(bool enable) {
    g_optKeepReadyGlob = enable;
    save_settings();
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (gc) {
        scan_friendly_units_from_pool(gc);
        for (int i = 0; i < g_unitCount; ++i) {
            g_units[i].keepReadyMode = -1;
            void* h = pool_lookup_human(gc, g_units[i].entityId);
            if (h && is_friendly_human(h) && can_local_control(h)) {
                bool busy = is_human_running_reload_anim(h) || !is_human_equipped_firearm(h);
                g_units[i].contactUntilMs = 0;
                g_units[i].transToGuarded = false;
                g_units[i].transUntilMs = 0;
                if (busy) {
                    g_units[i].holdingGuarded = false;
                    g_units[i].curEqpOvr = EQP_OVR_NONE;
                } else {
                    g_units[i].holdingGuarded = enable;
                    g_units[i].curEqpOvr = enable ? EQP_OVR_GUARDED : EQP_OVR_NONE;
                    apply_immediate_ready_pose(h, enable);
                }
                replay_record_unit_event(&g_units[i], h, get_game_time_ms());
            }
        }
    }
    g_coopForceBroadcast = true;
    set_status(enable ? "Keep Ready: ALL ON" : "Keep Ready: ALL OFF");
}

static void toggle_all_units_keep_ready_hotkey(void) {
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (gc) scan_friendly_units_from_pool(gc);
    bool anyOff = false;
    int ownedLive = 0;
    for (int i = 0; i < g_unitCount; ++i) {
        void* h = gc ? pool_lookup_human(gc, g_units[i].entityId) : NULL;
        if (!h || !is_friendly_human(h) || !is_human_alive(h) || !can_local_control(h)) continue;
        ownedLive++;
        if (!is_keep_ready_active(&g_units[i])) {
            anyOff = true;
        }
    }
    bool nextOn = (ownedLive > 0) ? anyOff : !g_optKeepReadyGlob;
    set_all_units_keep_ready(nextOn);
}

static void toggle_keep_ready_hotkey(void) {
    void* sel = get_selected_friendly_human();
    if (sel) {
        TrackedUnit* u = find_or_track_unit(sel);
        if (!u) return;
        bool nextOn = !is_keep_ready_active(u);
        bool busy = is_human_running_reload_anim(sel) || !is_human_equipped_firearm(sel);
        u->keepReadyMode = nextOn ? 1 : 0;
        u->contactUntilMs = 0;
        u->transToGuarded = false;
        u->transUntilMs = 0;
        if (busy) {
            u->holdingGuarded = false;
            u->curEqpOvr = EQP_OVR_NONE;
        } else {
            u->holdingGuarded = nextOn;
            u->curEqpOvr = nextOn ? EQP_OVR_GUARDED : EQP_OVR_NONE;
            /* Immediately update pose even while paused at 00:00 in Planning Mode! */
            apply_immediate_ready_pose(sel, nextOn);
        }
        replay_record_unit_event(u, sel, get_game_time_ms());
        g_coopForceBroadcast = true;
        char fb[32], buf[96];
        snprintf(buf, sizeof(buf), "%s Keep Ready -> %s", unit_display_name(u, fb, sizeof(fb)), nextOn ? "ON" : "OFF");
        set_status(buf);
    } else {
        g_optKeepReadyGlob = !g_optKeepReadyGlob;
        save_settings();
        void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
        if (gc) {
            scan_friendly_units_from_pool(gc);
            for (int i = 0; i < g_unitCount; ++i) {
                if (g_units[i].keepReadyMode >= 0) continue;
                void* h = pool_lookup_human(gc, g_units[i].entityId);
                if (h && is_friendly_human(h)) {
                    bool busy = is_human_running_reload_anim(h) || !is_human_equipped_firearm(h);
                    g_units[i].transToGuarded = false;
                    g_units[i].transUntilMs = 0;
                    if (busy) {
                        g_units[i].holdingGuarded = false;
                        g_units[i].curEqpOvr = EQP_OVR_NONE;
                    } else {
                        g_units[i].holdingGuarded = g_optKeepReadyGlob;
                        g_units[i].curEqpOvr = g_optKeepReadyGlob ? EQP_OVR_GUARDED : EQP_OVR_NONE;
                        apply_immediate_ready_pose(h, g_optKeepReadyGlob);
                    }
                    replay_record_unit_event(&g_units[i], h, get_game_time_ms());
                }
            }
        }
        g_coopForceBroadcast = true;
        char buf[96];
        snprintf(buf, sizeof(buf), "Global Keep Ready -> %s", g_optKeepReadyGlob ? "ON" : "OFF");
        set_status(buf);
    }
}

/* --- In-mission ImGui panel (no ImGui::PopID needed; clean < Value > selectors) --- */

static int draw_stepper_selector_w(const char* idTag, const char* valueLabel, float valWidth) {
    ImVec2 arrowSz = { 24.0f, 0.0f };
    ImVec2 valSz   = { valWidth, 0.0f };
    char lbl[64];
    int delta = 0;

    snprintf(lbl, sizeof(lbl), "<##prev_%s", idTag);
    if (g_igButton(lbl, &arrowSz)) delta = -1;
    g_igSameLine(0.0f, 4.0f);

    snprintf(lbl, sizeof(lbl), "%s##val_%s", valueLabel, idTag);
    if (g_igButton(lbl, &valSz)) delta = +1;
    g_igSameLine(0.0f, 4.0f);

    snprintf(lbl, sizeof(lbl), ">##next_%s", idTag);
    if (g_igButton(lbl, &arrowSz)) delta = +1;

    return delta;
}

static int draw_stepper_selector(const char* idTag, const char* valueLabel) {
    return draw_stepper_selector_w(idTag, valueLabel, 126.0f);
}

static const char* sprint_unit_label(int32_t mode) {
    if (mode < 0) return "Global";
    return mode ? "Tactical" : "Vanilla";
}

static const char* melee_unit_label(int32_t mode) {
    if (mode < 0) return "Global";
    return (mode == MELEE_STYLE_MUZZLE_STRIKE) ? "Strike" : "Vanilla";
}

static const char* keep_ready_unit_label(int32_t mode) {
    if (mode < 0) return "Global";
    return mode ? "ON" : "OFF";
}

static int g_panelTab = 0; /* 0 = Units, 1 = Stances & Cant, 2 = Safety & HUD */

static bool draw_panel_tab_button(const char* label, int tabIdx, float width) {
    bool active = (g_panelTab == tabIdx);
    int pushed = 0;
    if (g_igPushStyleCol && g_igPopStyleCol) {
        if (active) {
            if (g_igColBtn >= 0)    { g_igPushStyleCol(g_igColBtn,    RU_COL32(20, 108, 66, 255)); ++pushed; }
            if (g_igColBtnHov >= 0) { g_igPushStyleCol(g_igColBtnHov, RU_COL32(30, 136, 84, 255)); ++pushed; }
        } else {
            if (g_igColBtn >= 0)    { g_igPushStyleCol(g_igColBtn,    RU_COL32(8,  12,  17, 245)); ++pushed; }
            if (g_igColBtnHov >= 0) { g_igPushStyleCol(g_igColBtnHov, RU_COL32(18, 28,  38, 255)); ++pushed; }
        }
    }
    ImVec2 sz = { width, 24.0f };
    bool clicked = g_igButton(label, &sz);
    if (pushed > 0) g_igPopStyleCol(pushed);
    if (clicked) g_panelTab = tabIdx;
    return clicked;
}

static void draw_section_header(const char* title) {
    if (g_igTextColored) {
        ImVec4 hdrCol = { 165.0f / 255.0f, 245.0f / 255.0f, 200.0f / 255.0f, 1.0f };
        g_igTextColored(&hdrCol, "%s", title);
    } else {
        g_igText("%s", title);
    }
}

static bool draw_float_slider_or_stepper(const char* idTag, float* val, float minV, float maxV,
                                         float step, const char* fmt) {
    if (g_igSliderScalar) {
        float v = clamp_f(*val, minV, maxV);
        if (g_igSliderScalar(idTag, g_igDataTypeFloat, &v, &minV, &maxV, fmt, 0)) {
            *val = clamp_f(v, minV, maxV);
            return true;
        }
        return false;
    }
    char lbl[32];
    snprintf(lbl, sizeof(lbl), fmt, (double)(*val));
    int d = draw_stepper_selector(idTag, lbl);
    if (d != 0) {
        *val = clamp_f(*val + (float)d * step, minV, maxV);
        return true;
    }
    return false;
}

/* FitD-matched deep dark-slate + crisp emerald tactical theme (gamma-calibrated for DK2 ImGui) */
static int push_tactical_theme_colors(void) {
    if (!g_igPushStyleCol || !g_igPopStyleCol) return 0;
    int n = 0;
    #define PUSH_C(idx, col) if ((idx) >= 0) { g_igPushStyleCol((idx), (col)); ++n; }
    PUSH_C(g_igColText,       RU_COL32(228, 236, 242, 255));
    PUSH_C(g_igColWinBg,      RU_COL32(3,   5,   8,   246));
    PUSH_C(g_igColBorder,     RU_COL32(42,  165, 104, 225));
    PUSH_C(g_igColTitleBg,    RU_COL32(6,   10,  14,  250));
    PUSH_C(g_igColTitleBgAct, RU_COL32(8,   15,  20,  254));
    PUSH_C(g_igColTitleBgCol, RU_COL32(5,   8,   12,  230));
    PUSH_C(g_igColFrameBg,    RU_COL32(10,  14,  20,  255));
    PUSH_C(g_igColFrameBgHov, RU_COL32(18,  26,  34,  255));
    PUSH_C(g_igColFrameBgAct, RU_COL32(22,  36,  46,  255));
    PUSH_C(g_igColCheckMark,  RU_COL32(44,  178, 110, 255));
    PUSH_C(g_igColSliderGrab, RU_COL32(44,  178, 110, 255));
    PUSH_C(g_igColSliderAct,  RU_COL32(160, 255, 205, 255));
    PUSH_C(g_igColBtn,        RU_COL32(12,  18,  25,  255));
    PUSH_C(g_igColBtnHov,     RU_COL32(22,  34,  44,  255));
    PUSH_C(g_igColBtnAct,     RU_COL32(24,  110, 68,  255));
    PUSH_C(g_igColSep,        RU_COL32(34,  96,  68,  190));
    PUSH_C(g_igColScrollBg,   RU_COL32(5,   8,   12,  235));
    PUSH_C(g_igColScrollGrab, RU_COL32(34,  112, 74,  230));
    #undef PUSH_C
    return n;
}

static int push_tactical_theme_vars(void) {
    if (!g_igPushStyleVar || !g_igPopStyleVar) return 0;
    int n = 0;
    #define PUSH_V(idx, val) if ((idx) >= 0) { g_igPushStyleVar((idx), (val)); ++n; }
    PUSH_V(g_igVarWinRnd,      6.0f);
    PUSH_V(g_igVarFrameRnd,    3.0f);
    PUSH_V(g_igVarGrabRnd,     2.0f);
    PUSH_V(g_igVarWinBorder,   1.5f);
    PUSH_V(g_igVarFrameBorder, 1.0f);
    #undef PUSH_V
    return n;
}

static void update_imgui_input_capture(bool panelOpen) {
    if (!g_api || !g_api->CaptureGameInput) return;
    bool want = false;
    if (panelOpen && g_ppImGuiCtx && *g_ppImGuiCtx && g_offImGuiCtxIO >= 0) {
        const uint8_t* io = (const uint8_t*)(*g_ppImGuiCtx) + g_offImGuiCtxIO;
        bool wantMouse = (g_offImGuiIOWantMouse >= 0) && (*(const uint8_t*)(io + g_offImGuiIOWantMouse) != 0);
        bool wantKey   = (g_offImGuiIOWantKey   >= 0) && (*(const uint8_t*)(io + g_offImGuiIOWantKey)   != 0);
        want = wantMouse || wantKey;
    }
    if (want != g_capturingInput) {
        if (g_api->CaptureGameInput(want ? 1 : 0) == DK2ML_OK) {
            g_capturingInput = want;
        }
    }
}

static void draw_in_mission_panel(void* gameClient) {
    if (!g_optShowPanel || !g_imguiReady || !g_ppImGuiCtx || !*g_ppImGuiCtx || !gameClient) {
        update_imgui_input_capture(false);
        return;
    }
    /* dk2ml R28: capture game input ONLY while ImGui wants mouse/keyboard (prevents click-through without blocking map) */
    update_imgui_input_capture(true);

    int pushedCols = push_tactical_theme_colors();
    int pushedVars = push_tactical_theme_vars();

    bool open = g_optShowPanel;
    if (!g_igBegin("READY UP###HighReadyStancePanel", &open, g_igWinFlags)) {
        g_igEnd();
        if (pushedVars > 0) g_igPopStyleVar(pushedVars);
        if (pushedCols > 0) g_igPopStyleCol(pushedCols);
        if (!open) {
            g_optShowPanel = false;
            save_settings();
        }
        return;
    }

    if (!open) {
        g_optShowPanel = false;
        save_settings();
    }

    bool master = g_optMasterEnabled;
    if (g_igCheckbox("Master Enable##ru_master", &master)) {
        g_optMasterEnabled = master;
        save_settings();
        g_coopForceBroadcast = true;
        refresh_all_tracked_units();
    }
    ImVec2 btnSm = { 0.0f, 0.0f };
    g_igSameLine(145.0f, 0.0f);
    if (g_igButton("Keep Ready: All ON##ru_kr_all_on", &btnSm)) {
        set_all_units_keep_ready(true);
    }
    g_igSameLine(0.0f, 4.0f);
    if (g_igButton("Keep Ready: All OFF##ru_kr_all_off", &btnSm)) {
        set_all_units_keep_ready(false);
    }
    g_igSameLine(0.0f, 8.0f);
    if (g_igButton("Cant: All ON##ru_ca_all_on", &btnSm)) {
        set_all_units_cant_aim(true);
    }
    g_igSameLine(0.0f, 4.0f);
    if (g_igButton("Cant: All OFF##ru_ca_all_off", &btnSm)) {
        set_all_units_cant_aim(false);
    }

    /* Navigation tabs */
    draw_panel_tab_button("Units##ru_tab0", 0, 140.0f);
    g_igSameLine(0.0f, 6.0f);
    draw_panel_tab_button("Stances & Cant##ru_tab1", 1, 160.0f);
    g_igSameLine(0.0f, 6.0f);
    draw_panel_tab_button("Safety & HUD##ru_tab2", 2, 150.0f);
    g_igSeparator();

    if (g_panelTab == 1) {
        /* === TAB 1: STANCES & CANT === */
        const float colX = 185.0f;

        draw_section_header("Relaxed Low Ready (Out of Combat)");
        bool depLr = g_optDepressedLowReady;
        if (g_igCheckbox("Enable Relaxed Low Ready##ru_dep_lr", &depLr)) {
            g_optDepressedLowReady = depLr;
            save_settings();
            g_coopForceBroadcast = true;
            refresh_all_tracked_units();
        }
        g_igSameLine(230.0f, 0.0f);
        bool lookAim = g_optLookAtRaisesAim;
        if (g_igCheckbox("Raise Sights on Look-At / Pie##ru_look_aim", &lookAim)) {
            g_optLookAtRaisesAim = lookAim;
            save_settings();
            refresh_all_tracked_units();
        }

        g_igText("Applies To");
        g_igSameLine(colX, 0.0f);
        {
            int d = draw_stepper_selector_w("gdlrt", kDepressedTargetLabels[g_optDepressedTarget], 150.0f);
            if (d != 0) {
                g_optDepressedTarget = (g_optDepressedTarget + d + 3) % 3;
                save_settings();
                refresh_all_tracked_units();
            }
        }

        g_igText("Aim Return Delay");
        g_igSameLine(colX, 0.0f);
        if (draw_float_slider_or_stepper("##ru_aim_hold", &g_optAimHoldSec,
                                         AIM_HOLD_MIN_SEC, AIM_HOLD_MAX_SEC, 0.1f, "%.1f s")) {
            save_settings();
        }

        g_igSeparator();
        draw_section_header("Compressed Stances, Sprint & Melee");

        bool krGlob = g_optKeepReadyGlob;
        if (g_igCheckbox("Keep Ready Until Contact (Global)##ru_kr_glob", &krGlob)) {
            g_optKeepReadyGlob = krGlob;
            save_settings();
            g_coopForceBroadcast = true;
            refresh_all_tracked_units();
        }

        g_igText("Primary / PDW Stance");
        g_igSameLine(colX, 0.0f);
        {
            static const int32_t kPriOrder[4] = {
                STANCE_HIGH_READY, STANCE_HIGH_PORT, STANCE_LOW_READY, STANCE_LOW_PORT
            };
            int curIdx = 0;
            for (int k = 0; k < 4; ++k) {
                if (kPriOrder[k] == g_optGlobalPrimary) { curIdx = k; break; }
            }
            int d = draw_stepper_selector_w("gpri", stance_short_name(g_optGlobalPrimary), 150.0f);
            if (d != 0) {
                g_optGlobalPrimary = (int)kPriOrder[(curIdx + d + 4) % 4];
                save_settings();
                g_coopForceBroadcast = true;
                refresh_all_tracked_units();
            }
        }

        g_igText("Secondary Pistol");
        g_igSameLine(colX, 0.0f);
        {
            static const int32_t kPisOrder[3] = {
                PISTOL_HIGH_READY, PISTOL_LOW_READY, PISTOL_LOW_PORT
            };
            static const char* const kShortPis[3] = { "Low Port", "High Ready", "Low Ready" };
            int curIdx = 0;
            for (int k = 0; k < 3; ++k) {
                if (kPisOrder[k] == g_optGlobalPistol) { curIdx = k; break; }
            }
            int d = draw_stepper_selector_w("gpis", kShortPis[g_optGlobalPistol], 150.0f);
            if (d != 0) {
                g_optGlobalPistol = (int)kPisOrder[(curIdx + d + 3) % 3];
                save_settings();
                g_coopForceBroadcast = true;
                refresh_all_tracked_units();
            }
        }

        g_igText("Sprint Style");
        g_igSameLine(colX, 0.0f);
        {
            int d = draw_stepper_selector_w("gtac", g_optTacSprintGlob ? "Tactical" : "Vanilla", 150.0f);
            if (d != 0) {
                g_optTacSprintGlob = !g_optTacSprintGlob;
                save_settings();
                g_coopForceBroadcast = true;
                refresh_all_tracked_units();
            }
        }

        g_igText("Melee Style");
        g_igSameLine(colX, 0.0f);
        {
            int d = draw_stepper_selector_w("gmel", kMeleeStyleLabels[g_optMeleeStyle], 150.0f);
            if (d != 0) {
                g_optMeleeStyle = (g_optMeleeStyle + d + 2) % 2;
                save_settings();
                g_coopForceBroadcast = true;
            }
        }

        g_igText("Animation Speed");
        g_igSameLine(colX, 0.0f);
        if (draw_float_slider_or_stepper("##ru_anim_speed", &g_optAnimSpeed,
                                         ANIM_SPEED_MIN, ANIM_SPEED_MAX, 0.10f, "%.2fx")) {
            g_optAnimSpeed = clamp_anim_speed(g_optAnimSpeed);
            save_settings();
            apply_anim_speed_to_clips();
        }

        g_igText("Ready-Up Return Delay");
        g_igSameLine(colX, 0.0f);
        if (draw_float_slider_or_stepper("##ru_ready_delay", &g_optReadyDelaySec,
                                         READY_DELAY_MIN_SEC, READY_DELAY_MAX_SEC, 0.5f, "%.1f s")) {
            g_optReadyDelaySec = clamp_ready_delay(g_optReadyDelaySec);
            save_settings();
        }

        g_igSeparator();
        draw_section_header("Canted Aim");

        g_igText("Canted Mode (Global)");
        g_igSameLine(colX, 0.0f);
        {
            static const char* const kShortCant[3] = { "Off", "Auto (NVG/Dark)", "Always On" };
            int d = draw_stepper_selector_w("gcant", kShortCant[g_optGlobalCantMode], 150.0f);
            if (d != 0) {
                g_optGlobalCantMode = (g_optGlobalCantMode + d + 3) % 3;
                save_settings();
                g_coopForceBroadcast = true;
                refresh_all_tracked_units();
            }
        }

        g_igText("Canted Aim Priority");
        g_igSameLine(colX, 0.0f);
        {
            static const char* const kShortPri[2] = { "Canted Low Ready", "Full Canted Aim" };
            int d = draw_stepper_selector_w("gcpri", kShortPri[g_optCantPriority], 150.0f);
            if (d != 0) {
                g_optCantPriority = (g_optCantPriority + d + 2) % 2;
                save_settings();
                refresh_all_tracked_units();
            }
        }

        g_igText("Auto-Cant Trigger");
        g_igSameLine(colX, 0.0f);
        {
            static const char* const kShortTrig[5] = {
                "NVG + Night / View", "NVG View Only", "Night (NVG Off)", "Anytime NVG Eqp", "Off"
            };
            int d = draw_stepper_selector_w("gctrg", kShortTrig[g_optCantAutoTrigger], 150.0f);
            if (d != 0) {
                g_optCantAutoTrigger = (g_optCantAutoTrigger + d + 5) % 5;
                save_settings();
                refresh_all_tracked_units();
            }
        }
    } else if (g_panelTab == 2) {
        /* === TAB 2: SAFETY & HUD === */
        const float colX = 185.0f;

        draw_section_header("Teammate & Wall Muzzle Safety");
        bool tmHr = g_optTeammateHighReady;
        if (g_igCheckbox("Auto High Ready on Teammates##ru_tm_hr", &tmHr)) {
            g_optTeammateHighReady = tmHr;
            save_settings();
            g_coopForceBroadcast = true;
            refresh_all_tracked_units();
        }
        g_igSameLine(255.0f, 0.0f);
        bool ignCrouch = g_optIgnoreCrouchedTm;
        if (g_igCheckbox("Ignore Crouched##ru_ign_cr", &ignCrouch)) {
            g_optIgnoreCrouchedTm = ignCrouch;
            save_settings();
        }

        g_igText("Flagging Range");
        g_igSameLine(colX, 0.0f);
        if (draw_float_slider_or_stepper("##ru_tm_range", &g_optTeammateRange,
                                         TEAMMATE_RANGE_MIN, TEAMMATE_RANGE_MAX, 0.5f, "%.1f m")) {
            save_settings();
        }

        g_igText("Flagging Stance");
        g_igSameLine(colX, 0.0f);
        {
            static const char* const kShortTmSt[3] = { "High Ready", "High Port", "Unit's Stance" };
            int d = draw_stepper_selector_w("gtmst", kShortTmSt[g_optTeammateStance], 150.0f);
            if (d != 0) {
                g_optTeammateStance = (g_optTeammateStance + d + 3) % 3;
                save_settings();
                refresh_all_tracked_units();
            }
        }

        bool wallFold = g_optWallAutoFold;
        if (g_igCheckbox("Wall-Barrel Auto-Fold##ru_wall_fold", &wallFold)) {
            g_optWallAutoFold = wallFold;
            save_settings();
        }

        g_igText("Wall Fold Distance");
        g_igSameLine(colX, 0.0f);
        if (draw_float_slider_or_stepper("##ru_wall_dist", &g_optWallFoldDist,
                                         WALL_FOLD_MIN_DIST, WALL_FOLD_MAX_DIST, 0.05f, "%.2f m")) {
            save_settings();
        }

        g_igSeparator();
        draw_section_header("HUD Diamond Indicators");
        bool krInd = g_optShowKeepReadyIndicator;
        if (g_igCheckbox("Keep Ready (8h Red)##ru_kr_ind", &krInd)) {
            g_optShowKeepReadyIndicator = krInd;
            save_settings();
        }
        g_igSameLine(205.0f, 0.0f);
        bool cantInd = g_optShowCantIndicator;
        if (g_igCheckbox("Canted Aim (4h Cyan)##ru_cant_ind", &cantInd)) {
            g_optShowCantIndicator = cantInd;
            save_settings();
        }

        g_igText("Indicator Size Scale");
        g_igSameLine(colX, 0.0f);
        if (draw_float_slider_or_stepper("##ru_ind_scale", &g_optIndicatorScale,
                                         IND_SCALE_MIN, IND_SCALE_MAX, 0.10f, "%.2fx")) {
            save_settings();
        }

        g_igSeparator();
        draw_section_header("Active Hotkeys (rebind in Modloader Options)");
        {
            char k1[32], k2[32], k3[32], k4[32], k5[32], k6[32];
            format_hotkey_label(g_optCycleVk, g_optCycleMod, k1, sizeof(k1));
            format_hotkey_label(g_optGlobalCycleVk, g_optGlobalCycleMod, k2, sizeof(k2));
            format_hotkey_label(g_optKeepReadyVk, g_optKeepReadyMod, k3, sizeof(k3));
            format_hotkey_label(g_optKeepReadyAllVk, g_optKeepReadyAllMod, k4, sizeof(k4));
            format_hotkey_label(g_optCantVk, g_optCantMod, k5, sizeof(k5));
            format_hotkey_label(g_optCantAllVk, g_optCantAllMod, k6, sizeof(k6));
            g_igText("Cycle Unit: %-12s | Cycle Global:   %s", k1, k2);
            g_igText("Keep Ready: %-12s | Keep Ready All: %s", k3, k4);
            g_igText("Cant Unit:  %-12s | Cant All:       %s", k5, k6);
        }
    } else {
        /* === TAB 0: PER-UNIT SQUAD TABLE === */
        const char* primaryTeam = NULL;
        bool multiTeam = false;
        for (int i = 0; i < g_unitCount; ++i) {
            if (g_units[i].teamName[0] == '\0') continue;
            if (!primaryTeam) {
                primaryTeam = g_units[i].teamName;
            } else if (strcmp(primaryTeam, g_units[i].teamName) != 0) {
                multiTeam = true;
            }
        }

        void* sel = get_selected_friendly_human();
        char keyLbl[40], cantKeyLbl[40];
        format_hotkey_label(g_optCycleVk, g_optCycleMod, keyLbl, sizeof(keyLbl));
        format_hotkey_label(g_optCantVk, g_optCantMod, cantKeyLbl, sizeof(cantKeyLbl));
        if (primaryTeam && !multiTeam) {
            g_igText("Team: %s (%d)  [Stance: %s | Cant: %s]", primaryTeam, g_unitCount, keyLbl, cantKeyLbl);
        } else {
            g_igText("Friendly Units (%d)  [Stance: %s | Cant: %s]", g_unitCount, keyLbl, cantKeyLbl);
        }

        static const int32_t kUnitOrder[5] = {
            STANCE_INHERIT, STANCE_HIGH_READY, STANCE_HIGH_PORT, STANCE_LOW_READY, STANCE_LOW_PORT
        };
        static const int32_t kKrOrder[3]   = { -1, 1, 0 };
        static const int32_t kTsOrder[3]   = { -1, 1, 0 };
        static const int32_t kMsOrder[3]   = { -1, MELEE_STYLE_MUZZLE_STRIKE, MELEE_STYLE_VANILLA };
        static const int32_t kCantOrder[4] = { CANT_INHERIT, CANT_AUTO, CANT_ON, CANT_OFF };

        if (g_unitCount > 0) {
            if (g_igTextColored) {
                ImVec4 hdrCol = { 150.0f / 255.0f, 220.0f / 255.0f, 185.0f / 255.0f, 1.0f };
                g_igTextColored(&hdrCol, "   Unit");
                g_igSameLine(130.0f, 0.0f);
                g_igTextColored(&hdrCol, "Stance");
                g_igSameLine(280.0f, 0.0f);
                g_igTextColored(&hdrCol, "Keep Ready");
                g_igSameLine(406.0f, 0.0f);
                g_igTextColored(&hdrCol, "Sprint");
                g_igSameLine(532.0f, 0.0f);
                g_igTextColored(&hdrCol, "Melee");
                g_igSameLine(658.0f, 0.0f);
                g_igTextColored(&hdrCol, "Cant");
            } else {
                g_igText("   Unit");
                g_igSameLine(130.0f, 0.0f);
                g_igText("Stance");
                g_igSameLine(280.0f, 0.0f);
                g_igText("Keep Ready");
                g_igSameLine(406.0f, 0.0f);
                g_igText("Sprint");
                g_igSameLine(532.0f, 0.0f);
                g_igText("Melee");
                g_igSameLine(658.0f, 0.0f);
                g_igText("Cant");
            }
        }

        for (int i = 0; i < g_unitCount; ++i) {
            TrackedUnit* u = &g_units[i];
            void* h = pool_lookup_human(gameClient, u->entityId);
            if (!h || !is_friendly_human(h)) continue;
            resolve_unit_identity(u, h);
            bool alive = is_human_alive(h);
            bool isSel = (h == sel);
            bool localOwned = can_local_control(h);

            char fb[32], dispLbl[96];
            const char* uName = unit_display_name(u, fb, sizeof(fb));
            if (multiTeam && u->teamName[0] != '\0') {
                snprintf(dispLbl, sizeof(dispLbl), "[%s] %s%s", u->teamName, uName, alive ? "" : " [KIA]");
            } else {
                snprintf(dispLbl, sizeof(dispLbl), "%s%s", uName, alive ? "" : " [KIA]");
            }

            if (isSel && g_igTextColored) {
                ImVec4 hi = { 190.0f / 255.0f, 255.0f / 255.0f, 215.0f / 255.0f, 1.0f };
                g_igTextColored(&hi, ">> %.14s", dispLbl);
            } else {
                g_igText("   %.14s", dispLbl);
            }
            g_igSameLine(130.0f, 0.0f);

            if (!localOwned) {
                int32_t rSt = u->isRemoteSynced ? u->remotePrimary : STANCE_LOW_PORT;
                bool    rKr = u->isRemoteSynced ? u->remoteKeepReady : false;
                bool    rTs = u->isRemoteSynced ? u->remoteTacSprint : false;
                int32_t rMs = u->isRemoteSynced ? u->remoteMeleeStyle : MELEE_STYLE_VANILLA;
                int32_t rCa = u->isRemoteSynced ? u->remoteCantMode : CANT_OFF;
                g_igText("[Co-op] %s | Keep Ready:%s | %s | %s | %s",
                         stance_short_name(rSt),
                         rKr ? "ON" : "OFF",
                         rTs ? "Tactical" : "Vanilla",
                         (rMs == MELEE_STYLE_MUZZLE_STRIKE) ? "Strike" : "Vanilla",
                         cant_short_label(rCa));
                continue;
            }

            int curIdx = 0;
            for (int k = 0; k < 5; ++k) {
                if (kUnitOrder[k] == u->stance) { curIdx = k; break; }
            }
            char tag[16];
            snprintf(tag, sizeof(tag), "u%d", i);
            int d = draw_stepper_selector_w(tag, stance_short_name(u->stance), 86.0f);
            if (d != 0) {
                u->stance = kUnitOrder[(curIdx + d + 5) % 5];
                save_unit_stance_ini(u->humanId, u->stance);
                refresh_unit_pose_if_ready(h);
                replay_record_unit_event(u, h, get_game_time_ms());
                g_coopForceBroadcast = true;
            }

            g_igSameLine(280.0f, 0.0f);
            int krIdx = 0;
            for (int k = 0; k < 3; ++k) {
                if (kKrOrder[k] == u->keepReadyMode) { krIdx = k; break; }
            }
            char krTag[16];
            snprintf(krTag, sizeof(krTag), "kr%d", i);
            int dkr = draw_stepper_selector_w(krTag, keep_ready_unit_label(u->keepReadyMode), 56.0f);
            if (dkr != 0) {
                u->keepReadyMode = kKrOrder[(krIdx + dkr + 3) % 3];
                bool effKr = is_keep_ready_active(u);
                bool busy = is_human_running_reload_anim(h) || !is_human_equipped_firearm(h);
                u->contactUntilMs = 0;
                u->transToGuarded = false;
                u->transUntilMs = 0;
                if (!busy) {
                    u->holdingGuarded = effKr;
                    u->curEqpOvr = effKr ? EQP_OVR_GUARDED : EQP_OVR_NONE;
                    apply_immediate_ready_pose(h, effKr);
                }
                replay_record_unit_event(u, h, get_game_time_ms());
                g_coopForceBroadcast = true;
            }

            g_igSameLine(406.0f, 0.0f);
            int tsIdx = 0;
            for (int k = 0; k < 3; ++k) {
                if (kTsOrder[k] == u->tacSprintMode) { tsIdx = k; break; }
            }
            char tsTag[16];
            snprintf(tsTag, sizeof(tsTag), "ts%d", i);
            int dt = draw_stepper_selector_w(tsTag, sprint_unit_label(u->tacSprintMode), 64.0f);
            if (dt != 0) {
                u->tacSprintMode = kTsOrder[(tsIdx + dt + 3) % 3];
                save_unit_tac_sprint_ini(u->humanId, u->tacSprintMode);
                refresh_unit_pose_if_ready(h);
                replay_record_unit_event(u, h, get_game_time_ms());
                g_coopForceBroadcast = true;
            }

            g_igSameLine(532.0f, 0.0f);
            int msIdx = 0;
            for (int k = 0; k < 3; ++k) {
                if (kMsOrder[k] == u->meleeStyleMode) { msIdx = k; break; }
            }
            char msTag[16];
            snprintf(msTag, sizeof(msTag), "ms%d", i);
            int dm = draw_stepper_selector_w(msTag, melee_unit_label(u->meleeStyleMode), 64.0f);
            if (dm != 0) {
                u->meleeStyleMode = kMsOrder[(msIdx + dm + 3) % 3];
                save_unit_melee_style_ini(u->humanId, u->meleeStyleMode);
                replay_record_unit_event(u, h, get_game_time_ms());
                g_coopForceBroadcast = true;
            }

            g_igSameLine(658.0f, 0.0f);
            int caIdx = 0;
            for (int k = 0; k < 4; ++k) {
                if (kCantOrder[k] == u->cantAimMode) { caIdx = k; break; }
            }
            char caTag[16];
            snprintf(caTag, sizeof(caTag), "ca%d", i);
            int dc = draw_stepper_selector_w(caTag, cant_short_label(u->cantAimMode), 72.0f);
            if (dc != 0) {
                u->cantAimMode = kCantOrder[(caIdx + dc + 4) % 4];
                u->lastCantActive = is_canted_aim_active_for_human(h);
                save_unit_cant_aim_ini(u->humanId, u->cantAimMode);
                refresh_unit_pose_if_ready(h);
                replay_record_unit_event(u, h, get_game_time_ms());
                g_coopForceBroadcast = true;
            }
        }

        if (g_unitCount > 0) {
            g_igSeparator();
            if (g_igButton("Reset All Units to Global", &btnSm)) {
                for (int i = 0; i < g_unitCount; ++i) {
                    g_units[i].stance = STANCE_INHERIT;
                    g_units[i].keepReadyMode = -1;
                    g_units[i].tacSprintMode = -1;
                    g_units[i].meleeStyleMode = -1;
                    g_units[i].cantAimMode = CANT_INHERIT;
                    save_unit_stance_ini(g_units[i].humanId, STANCE_INHERIT);
                    save_unit_tac_sprint_ini(g_units[i].humanId, -1);
                    save_unit_melee_style_ini(g_units[i].humanId, -1);
                    save_unit_cant_aim_ini(g_units[i].humanId, CANT_INHERIT);
                }
                g_coopForceBroadcast = true;
                refresh_all_tracked_units();
                set_status("All units reset to Global settings.");
            }
        }
    }

    if (g_statusMsg[0] != '\0' && GetTickCount64() < g_statusUntilMs) {
        g_igSeparator();
        if (g_igTextColored) {
            ImVec4 col = { 160.0f / 255.0f, 240.0f / 255.0f, 195.0f / 255.0f, 1.0f };
            g_igTextColored(&col, "%s", g_statusMsg);
        } else {
            g_igText("%s", g_statusMsg);
        }
    }

    g_igEnd();
    if (pushedVars > 0) g_igPopStyleVar(pushedVars);
    if (pushedCols > 0) g_igPopStyleCol(pushedCols);
}

/* --- Esc menu button callback --- */

static void on_esc_menu_button(void* item, float cx, float cy, void* user) {
    (void)item; (void)cx; (void)cy; (void)user;
    g_optShowPanel = !g_optShowPanel;
    save_settings();
}

/* --- Replay data save / load / record / playback (dk2ml API v3) --- */

static void replay_record_unit_event(TrackedUnit* u, const void* human, int32_t nowMs) {
    if (!u || !human || is_replay_active() || g_recCount >= REPLAY_MAX_EVENTS) return;
    int32_t pri = get_effective_primary_stance(human);
    int32_t pis = get_effective_pistol_stance(human);
    int32_t kr  = is_keep_ready_active_for_human(human, u) ? 1 : 0;
    int32_t ts  = is_tac_sprint_active_for_human(human) ? 1 : 0;
    int32_t ovr = (int32_t)u->curEqpOvr;
    int32_t ms  = (get_effective_melee_style(human) == MELEE_STYLE_MUZZLE_STRIKE) ? 2 : 1;
    int32_t mf  = u->meleeInProgress
                ? (0x01 | 0x20
                   | (u->meleeFromReady  ? 0x02 : 0)
                   | (u->meleeFromDepLr  ? 0x04 : 0)
                   | (u->meleeFromCantLr ? 0x08 : 0)
                   | (u->meleeCanted     ? 0x10 : 0))
                : 0;
    int32_t af  = 0x01 | 0x40
                | (is_depressed_low_ready_active_for_human(human) ? 0x02 : 0)
                | (u->isAimingAtTarget ? 0x04 : 0)
                | (u->flaggingTeammate ? 0x08 : 0)
                | (is_canted_aim_active_for_human(human) ? 0x10 : 0)
                | (is_human_undercover(human) ? 0x20 : 0);

    if (u->lastRecPri == pri && u->lastRecPis == pis &&
        u->lastRecKr == kr && u->lastRecTs == ts && u->lastRecOvr == ovr &&
        u->lastRecMs == ms && u->lastRecMf == mf && u->lastRecAimFlags == af) {
        return;
    }
    ReplayEvent* ev = &g_recEvents[g_recCount++];
    ev->timeMs     = nowMs;
    ev->entityId   = u->entityId;
    ev->priStance  = (uint8_t)pri;
    ev->pisStance  = (uint8_t)pis;
    ev->keepReady  = (uint8_t)kr;
    ev->tacSprint  = (uint8_t)ts;
    ev->eqpOvr     = (uint8_t)ovr;
    ev->meleeStyle = (uint8_t)ms;
    ev->meleeFlags = (uint8_t)mf;
    ev->aimFlags   = (uint8_t)af;

    u->lastRecPri      = pri;
    u->lastRecPis      = pis;
    u->lastRecKr       = kr;
    u->lastRecTs       = ts;
    u->lastRecOvr      = ovr;
    u->lastRecMs       = ms;
    u->lastRecMf       = mf;
    u->lastRecAimFlags = af;
}

static void replay_record_tick(void* gameClient) {
    if (!gameClient || is_replay_active() || g_recCount >= REPLAY_MAX_EVENTS) return;
    int32_t nowMs = get_game_time_ms();
    for (int i = 0; i < g_unitCount && g_recCount < REPLAY_MAX_EVENTS; ++i) {
        TrackedUnit* u = &g_units[i];
        void* h = pool_lookup_human(gameClient, u->entityId);
        if (!h || !is_friendly_human(h)) continue;
        replay_record_unit_event(u, h, nowMs);
    }
}

static void replay_playback_tick(void* gameClient) {
    if (!gameClient || !is_replay_active()) return;
    float wantSpd = get_active_anim_speed();
    if (fabsf(wantSpd - g_appliedAnimSpeed) > 0.001f) {
        apply_anim_speed_to_clips();
    }
    if (!g_playHasData) return;

    int32_t nowMs = get_game_time_ms();
    for (int i = 0; i < g_unitCount; ++i) {
        TrackedUnit* u = &g_units[i];
        void* h = pool_lookup_human(gameClient, u->entityId);
        if (!h || !is_friendly_human(h)) continue;

        /* Detect replay rewind / scrub and clear stale non-ready flags so pose refreshes immediately */
        if (nowMs < u->lastGameTimeMs) {
            u->isNonReadyState   = false;
            u->meleeInProgress   = false;
            u->reloadHoldUntilMs = 0;
            u->lastPlayOvr       = -99;
            u->lastPlayAimFlags  = -99;
        }
        u->lastGameTimeMs = nowMs;

        int32_t pri = 0, pis = 0;
        bool kr = false, ts = false, dlr = false, aim = false, flg = false, cnt = false;
        uint8_t ovr = EQP_OVR_NONE;
        replay_lookup_state(u->entityId, nowMs, &pri, &pis, &kr, &ts, &ovr, NULL, NULL, &dlr, &aim, &flg, &cnt);
        int32_t krI  = kr ? 1 : 0;
        int32_t tsI  = ts ? 1 : 0;
        int32_t ovrI = (int32_t)ovr;
        int32_t afI  = (dlr ? 2 : 0) | (aim ? 4 : 0) | (flg ? 8 : 0) | (cnt ? 16 : 0);
        int32_t prevOvr = u->lastPlayOvr;
        bool ovrChanged = (prevOvr != ovrI);
        bool aimChanged = (u->lastPlayAimFlags != afI);
        bool stChanged  = (u->lastPlayPri != pri || u->lastPlayPis != pis ||
                           u->lastPlayKr != krI || u->lastPlayTs != tsI);
        if (stChanged || ovrChanged || aimChanged) {
            u->lastPlayPri      = pri;
            u->lastPlayPis      = pis;
            u->lastPlayKr       = krI;
            u->lastPlayTs       = tsI;
            u->lastPlayOvr      = ovrI;
            u->lastPlayAimFlags = afI;
            u->isAimingAtTarget = aim;
            u->flaggingTeammate = flg;
            u->lastCantActive   = cnt;
            if (ovrChanged && (ovr != EQP_OVR_NONE || prevOvr > EQP_OVR_NONE)) {
                /* Drive pose directly even if delta-compressed replay snapshots
                 * didn't fire OnNewStateReceived while the trooper was standing still.
                 * Never force "idle" on initial replay load (-99 -> EQP_OVR_NONE),
                 * and never touch animations while a non-firearm handheld/tool is equipped. */
                if (!is_human_equipped_firearm(h)) {
                    /* Leave grenade throw / tool animations untouched */
                } else if (ovr == EQP_OVR_READIED_TO_GUARDED) {
                    const char* cur = get_primary_running_anim_name(h);
                    if (g_callSetPrimaryAnim && !g_inRefresh && is_human_alive(h) &&
                        cur && !strstr(cur, "weaponless") && !strstr(cur, "unarmed")) {
                        g_inRefresh = true;
                        g_callSetPrimaryAnim(h, "lowerweapon", 0, 0.0f, true);
                        g_inRefresh = false;
                    }
                } else if (ovr == EQP_OVR_GUARDED) {
                    apply_immediate_ready_pose(h, true);
                } else if (ovr == EQP_OVR_GUARDED_TO_READIED) {
                    const char* cur = get_primary_running_anim_name(h);
                    if (g_callSetPrimaryAnim && !g_inRefresh && is_human_alive(h) &&
                        cur && !strstr(cur, "weaponless") && !strstr(cur, "unarmed")) {
                        g_inRefresh = true;
                        g_callSetPrimaryAnim(h, "raiseweapon", 0, 0.0f, true);
                        g_inRefresh = false;
                    }
                } else {
                    apply_immediate_ready_pose(h, false);
                }
            } else {
                refresh_unit_pose_if_ready(h);
            }
        } else if (!u->isNonReadyState && !u->meleeInProgress && (cnt || dlr)) {
            /* Keep standing/walking aim & canted LRC synced even across replay scrubs/post-reload */
            refresh_unit_aim_pose(h);
            if (cnt && pri == STANCE_LOW_READY) {
                const char* curLrc = get_primary_running_anim_name(h);
                if (curLrc && (strcmp(curLrc, "hr_rifle_idle_lrc") == 0 || strcmp(curLrc, "hr_rifle_walk_lrc") == 0)) {
                    refresh_unit_pose_if_ready(h);
                }
            }
        }
    }
}

static void on_replay_save(DK2ML_ReplayWriter* out, void* user) {
    (void)user;
    if (!g_api || !g_api->ReplayWrite || !out) return;
    ReplayHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic           = REPLAY_MAGIC;
    hdr.version         = REPLAY_VERSION;
    hdr.masterEnabled   = (uint8_t)((g_optMasterEnabled ? 0x01u : 0u) |
                                    0x02u |
                                    (g_optDepressedLowReady ? 0x04u : 0u));
    hdr.globalPrimary   = (uint8_t)g_optGlobalPrimary;
    hdr.globalPistol    = (uint8_t)g_optGlobalPistol;
    hdr.globalTacSprint = g_optTacSprintGlob ? 1 : 0;
    hdr.globalKeepReady  = g_optKeepReadyGlob ? 1 : 0;
    hdr.globalMeleeStyle = (g_optMeleeStyle == MELEE_STYLE_MUZZLE_STRIKE) ? 2 : 1;
    hdr.animSpeedPct     = (uint16_t)lroundf(clamp_anim_speed(g_optAnimSpeed) * 100.0f);
    hdr.eventCount      = g_recCount;

    if (g_api->ReplayWrite(out, &hdr, sizeof(hdr)) != DK2ML_OK) return;
    if (g_recCount > 0) {
        g_api->ReplayWrite(out, g_recEvents, (size_t)g_recCount * sizeof(ReplayEvent));
    }
    g_api->Log("replay: saved %u Ready Up state events (speed=%.2fx).", g_recCount, (float)hdr.animSpeedPct / 100.0f);
}

static void on_replay_load(const void* data, size_t size, void* user) {
    (void)user;
    g_playHasData = false;
    g_playCount = 0;
    for (int i = 0; i < g_unitCount; ++i) {
        g_units[i].lastPlayPri      = -99;
        g_units[i].lastPlayPis      = -99;
        g_units[i].lastPlayKr       = -99;
        g_units[i].lastPlayTs       = -99;
        g_units[i].lastPlayOvr      = -99;
        g_units[i].lastPlayAimFlags = -99;
    }

    if (!data || size < sizeof(ReplayHeader)) {
        apply_anim_speed_to_clips();
        g_api->Log("replay: no Ready Up data in file (using current local settings).");
        return;
    }

    ReplayHeader hdr;
    memcpy(&hdr, data, sizeof(hdr));
    if (hdr.magic != REPLAY_MAGIC || hdr.version != REPLAY_VERSION) {
        apply_anim_speed_to_clips();
        return;
    }
    uint32_t maxFit = (uint32_t)((size - sizeof(ReplayHeader)) / sizeof(ReplayEvent));
    uint32_t cnt = hdr.eventCount;
    if (cnt > maxFit) cnt = maxFit;
    if (cnt > REPLAY_MAX_EVENTS) cnt = REPLAY_MAX_EVENTS;

    if (hdr.globalPrimary > STANCE_LOW_READY) hdr.globalPrimary = STANCE_HIGH_READY;
    if (hdr.globalPistol > PISTOL_LOW_READY)  hdr.globalPistol  = PISTOL_HIGH_READY;
    if (hdr.globalMeleeStyle > 2) hdr.globalMeleeStyle = 0;
    if (hdr.animSpeedPct < 50 || hdr.animSpeedPct > 250) hdr.animSpeedPct = 100;

    g_playHeader = hdr;
    g_playCount = cnt;
    if (cnt > 0) {
        memcpy(g_playEvents, (const uint8_t*)data + sizeof(ReplayHeader), (size_t)cnt * sizeof(ReplayEvent));
    }
    g_playHasData = true;
    apply_anim_speed_to_clips();
    g_api->Log("replay: loaded %u Ready Up state events (master=%u, depLR=%u, speed=%.2fx).",
               g_playCount, (unsigned)(replay_header_master_enabled() ? 1 : 0),
               (unsigned)(replay_header_depressed_low_ready() ? 1 : 0),
               (float)g_playHeader.animSpeedPct / 100.0f);
}

/* --- Events --- */

static void on_map_loaded(const DK2ML_Event* ev, void* user) {
    (void)user;
    g_unitCount = 0;
    g_ctxDepth = 0;
    g_lastPoolScanMs = 0;
    g_coopOutHead = g_coopOutTail = 0;
    g_coopForceBroadcast = true;
    g_inMission = true;
    /* Do NOT clear g_playHasData here: on_replay_load can fire before MAP_LOADED and
     * before IsReplaying() becomes true (see dk2ml.h AddReplayData docs). */
    if (!is_replay_active()) {
        g_recCount = 0;
    }
    resolve_custom_clips();
    apply_anim_speed_to_clips();
    void* gc = (ev && ev->gameClient) ? ev->gameClient : (g_ppGameClient ? *g_ppGameClient : NULL);
    if (gc) {
        scan_friendly_units_from_pool(gc);
        if (!is_replay_active()) {
            replay_record_tick(gc);
        }
    }
}

static void on_state_changed(const DK2ML_Event* ev, void* user) {
    (void)user;
    if (!ev) return;
    if (ev->newState == g_gameStateRunning || is_replay_active()) {
        g_inMission = true;
    } else {
        g_inMission = false;
        g_unitCount = 0;
        g_ctxDepth = 0;
        g_playHasData = false;
        g_playCount = 0;
        update_imgui_input_capture(false);
        apply_anim_speed_to_clips();
    }
}

static bool is_standing_shooting_idle_anim(const char* anim) {
    if (!anim || !anim[0]) return false;
    if (strstr(anim, "idle") == NULL) return false;
    if (strstr(anim, "idle_low") != NULL ||
        strstr(anim, "idle_hr") != NULL ||
        strstr(anim, "idle_hp") != NULL ||
        strstr(anim, "idle_lrc") != NULL ||
        strstr(anim, "high_ready") != NULL ||
        strstr(anim, "high_port") != NULL ||
        strstr(anim, "lowerweapon") != NULL ||
        strstr(anim, "raiseweapon") != NULL ||
        strstr(anim, "weaponless") != NULL ||
        strstr(anim, "unarmed") != NULL ||
        strstr(anim, "crouch") != NULL ||
        strstr(anim, "sprint") != NULL ||
        strstr(anim, "walk") != NULL ||
        strstr(anim, "run") != NULL ||
        strstr(anim, "reload") != NULL ||
        strstr(anim, "fire") != NULL ||
        strstr(anim, "change") != NULL ||
        strstr(anim, "drag") != NULL ||
        strstr(anim, "grenade") != NULL ||
        strstr(anim, "throw") != NULL ||
        strstr(anim, "breach") != NULL ||
        strstr(anim, "hammer") != NULL ||
        strstr(anim, "bolt_cutter") != NULL ||
        strstr(anim, "crowbar") != NULL ||
        strstr(anim, "device") != NULL ||
        strstr(anim, "torch") != NULL ||
        strstr(anim, "dshk") != NULL ||
        strstr(anim, "melee") != NULL ||
        strstr(anim, "_hit") != NULL) {
        return false;
    }
    return true;
}

static void keep_ready_live_tick(void* gameClient) {
    if (!gameClient || !g_optMasterEnabled || !g_keepReadySymbolsOk || !g_callSetPrimaryAnim || g_inRefresh) return;
    int32_t now = get_game_time_ms();
    if (now <= 0) return;

    int32_t delayMs = (int32_t)lroundf(clamp_ready_delay(g_optReadyDelaySec) * 1000.0f);

    for (int i = 0; i < g_unitCount; ++i) {
        TrackedUnit* u = &g_units[i];
        void* h = pool_lookup_human(gameClient, u->entityId);
        if (!h || !is_friendly_human(h) || !is_human_alive(h)) continue;

        /* 1-frame post-reload / crouch-stand-up recovery (runs even before stateStalled so
         * stationary troopers never flash flat native idle_aim after reloading):
         * settle immediately into True Low Ready (or Canted True Low Ready) and hold for
         * postHoldMs before Keep Ready lowers into the Layer-2 stance. */
        bool reloadingLive = is_human_running_reload_anim(h) || is_human_running_special_action_anim(h);
        bool crouchingLive = is_human_running_crouch_anim(h);
        const char* curLive = get_primary_running_anim_name(h);
        int32_t postHoldMs = (delayMs > 1200) ? delayMs : 1200;
        if (reloadingLive) {
            u->reloadHoldUntilMs = now + 750;
            if (!is_dwc_active_for_human(h) && u->contactUntilMs < now + postHoldMs) {
                u->contactUntilMs = now + postHoldMs;
            }
            if (!is_server_human_in_contact(u->entityId) && !is_dwc_active_for_human(h)) {
                u->aimHoldUntilMs = 0;
                u->isAimingAtTarget = false;
            }
        } else if (crouchingLive && now < u->reloadHoldUntilMs) {
            u->reloadHoldUntilMs = now + 450;
            if (!is_dwc_active_for_human(h) && u->contactUntilMs < now + postHoldMs) {
                u->contactUntilMs = now + postHoldMs;
            }
        } else if (!u->meleeInProgress && is_human_equipped_firearm(h) &&
                   curLive && is_standing_shooting_idle_anim(curLive) &&
                   (u->isNonReadyState || now < u->reloadHoldUntilMs)) {
            bool wasNonReady = u->isNonReadyState;
            u->isNonReadyState = false;
            if (wasNonReady && now < u->reloadHoldUntilMs) {
                if (!is_dwc_active_for_human(h) && u->contactUntilMs < now + postHoldMs) {
                    u->contactUntilMs = now + postHoldMs;
                }
                if (!is_server_human_in_contact(u->entityId) && !is_dwc_active_for_human(h)) {
                    u->aimHoldUntilMs = 0;
                    u->isAimingAtTarget = false;
                }
            }
            u->lastCantActive = is_canted_aim_active_for_human(h);
            refresh_unit_aim_pose(h);
            if (wasNonReady) {
                replay_record_unit_event(u, h, now);
            }
        }

        bool stateStalled = (now - u->lastStatePacketMs >= 90);
        if (!stateStalled) continue;

        /* Layer 1 & Teammate-Flagging stationary update: runs for ALL friendly units
         * (even when Keep Ready is OFF) so a stationary trooper snaps up to full ADS on
         * enemy contact, raises to High Ready when a teammate crosses their muzzle line,
         * and returns smoothly to True Low Ready once clear. */
        if (!u->meleeInProgress && !u->isNonReadyState &&
            !is_human_running_reload_anim(h) && is_human_equipped_firearm(h)) {
            bool directCtrl = is_dwc_active_for_human(h);
            bool serverContact = is_server_human_in_contact(u->entityId);
            bool lookAtAim = g_optLookAtRaisesAim && !directCtrl && ru_has_active_aim_order(u->entityId);
            bool rawTargetAim = serverContact || directCtrl || lookAtAim;
            if (rawTargetAim) {
                u->aimHoldUntilMs = now + get_aim_hold_ms();
            }
            bool newAiming = rawTargetAim || (now < u->aimHoldUntilMs);
            bool nowCant = is_canted_aim_active_for_human(h);
            if (newAiming != u->isAimingAtTarget || nowCant != u->lastCantActive) {
                bool cantChanged = (nowCant != u->lastCantActive);
                u->isAimingAtTarget = newAiming;
                u->lastCantActive = nowCant;
                if (cantChanged) {
                    refresh_unit_pose_if_ready(h);
                } else {
                    refresh_unit_aim_pose(h);
                }
                replay_record_unit_event(u, h, now);
            } else if (is_depressed_low_ready_active_for_human(h) || nowCant) {
                /* Catch initial planning-mode idle_aim or live NVG view toggle without restarting matching loops */
                refresh_unit_aim_pose(h);
                if (nowCant && get_effective_primary_stance(h) == STANCE_LOW_READY) {
                    const char* curLrc = get_primary_running_anim_name(h);
                    if (curLrc && (strcmp(curLrc, "hr_rifle_idle_lrc") == 0 || strcmp(curLrc, "hr_rifle_walk_lrc") == 0)) {
                        refresh_unit_pose_if_ready(h);
                    }
                }
            }

            /* Stationary teammate-flagging check using Human_Client::m_aimDirection */
            if (!is_keep_ready_active_for_human(h, u) && g_offHumanClientAimDir >= 0 && !is_human_undercover(h)) {
                const Vec3* clientAim = (const Vec3*)((const uint8_t*)h + g_offHumanClientAimDir);
                bool allowFlag = (!serverContact && !directCtrl);
                bool rawFlag = allowFlag && is_flagging_teammate_dir(h, u->entityId, clientAim, u->flaggingTeammate);
                if (rawFlag) {
                    u->teammateHoldUntilMs = now + TEAMMATE_FLAG_HOLD_MS;
                }
                bool newFlag = allowFlag && (rawFlag || (now < u->teammateHoldUntilMs));
                u->flaggingTeammate = newFlag;

                const char* curAnim = get_primary_running_anim_name(h);
                if (newFlag) {
                    if (!u->holdingGuarded && curAnim && is_standing_shooting_idle_anim(curAnim)) {
                        u->holdingGuarded = true;
                        u->transToGuarded = true;
                        u->transUntilMs = now + get_transition_ms();
                        u->curEqpOvr = EQP_OVR_READIED_TO_GUARDED;
                        g_inRefresh = true;
                        g_callSetPrimaryAnim(h, "lowerweapon", 0, 0.0f, true);
                        g_inRefresh = false;
                        replay_record_unit_event(u, h, now);
                    } else if (u->holdingGuarded && u->transToGuarded && now >= u->transUntilMs) {
                        u->transToGuarded = false;
                        u->curEqpOvr = EQP_OVR_GUARDED;
                        apply_immediate_ready_pose(h, true);
                        replay_record_unit_event(u, h, now);
                    }
                } else if (u->holdingGuarded && !u->wallBlocked) {
                    u->holdingGuarded = false;
                    u->transToGuarded = false;
                    u->transUntilMs = now + get_transition_ms();
                    u->curEqpOvr = EQP_OVR_GUARDED_TO_READIED;
                    g_inRefresh = true;
                    g_callSetPrimaryAnim(h, "raiseweapon", 0, 0.0f, true);
                    g_inRefresh = false;
                    replay_record_unit_event(u, h, now);
                } else if (!u->transToGuarded && u->curEqpOvr == EQP_OVR_GUARDED_TO_READIED && now >= u->transUntilMs) {
                    u->curEqpOvr = EQP_OVR_NONE;
                    apply_immediate_ready_pose(h, false);
                    replay_record_unit_event(u, h, now);
                }
            }
        }

        if (!is_keep_ready_active_for_human(h, u)) continue;

        if (u->meleeInProgress || reloadingLive ||
            crouchingLive || now < u->reloadHoldUntilMs ||
            !is_human_equipped_firearm(h)) {
            u->holdingGuarded = false;
            u->transToGuarded = false;
            u->transUntilMs = 0;
            u->curEqpOvr = EQP_OVR_NONE;
            continue;
        }

        const char* cur = get_primary_running_anim_name(h);
        if (!cur) continue;

        bool directCtrl = is_dwc_active_for_human(h);
        bool aimOrder   = (!directCtrl) && ru_has_active_aim_order(u->entityId);
        bool inContact  = directCtrl
            ? false
            : (is_server_human_in_contact(u->entityId) || aimOrder);

        if (directCtrl) {
            u->contactUntilMs = 0;
        }

        if (inContact) {
            u->contactUntilMs = now + delayMs;
            if (u->holdingGuarded) {
                u->holdingGuarded = false;
                u->transToGuarded = false;
                u->transUntilMs = now + get_transition_ms();
                u->curEqpOvr = EQP_OVR_GUARDED_TO_READIED;
                g_inRefresh = true;
                g_callSetPrimaryAnim(h, "raiseweapon", 0, 0.0f, true);
                g_inRefresh = false;
                replay_record_unit_event(u, h, now);
            } else if (!u->transToGuarded && u->curEqpOvr == EQP_OVR_GUARDED_TO_READIED && now >= u->transUntilMs) {
                u->curEqpOvr = EQP_OVR_NONE;
                apply_immediate_ready_pose(h, false);
                replay_record_unit_event(u, h, now);
            }
            continue;
        }

        if (u->holdingGuarded) {
            if (u->transToGuarded && now >= u->transUntilMs) {
                u->transToGuarded = false;
                u->curEqpOvr = EQP_OVR_GUARDED;
                apply_immediate_ready_pose(h, true);
                replay_record_unit_event(u, h, now);
            } else if (!u->transToGuarded && is_standing_shooting_idle_anim(cur)) {
                u->curEqpOvr = EQP_OVR_GUARDED;
                apply_immediate_ready_pose(h, true);
                replay_record_unit_event(u, h, now);
            }
            continue;
        }

        if (now >= u->contactUntilMs && is_standing_shooting_idle_anim(cur)) {
            u->holdingGuarded = true;
            u->transToGuarded = true;
            u->transUntilMs = now + get_transition_ms();
            u->curEqpOvr = EQP_OVR_READIED_TO_GUARDED;
            g_inRefresh = true;
            g_callSetPrimaryAnim(h, "lowerweapon", 0, 0.0f, true);
            g_inRefresh = false;
            replay_record_unit_event(u, h, now);
        }
    }
}

/* --- Keep Ready 8-o'clock Red Diamond HUD Indicator (Live, Co-op & Replay) --- */

static void on_gui_loaded(const DK2ML_Event* ev, void* user) {
    (void)ev;
    (void)user;
    g_radialMenuItem = NULL;
}

static bool is_radial_menu_open(void) {
    if (!g_api || !g_api->GuiFind || !g_api->GuiIsShown) return false;
    if (!g_radialMenuItem) {
        g_radialMenuItem = g_api->GuiFind(NULL, "#waypoint_menu");
    }
    return (g_radialMenuItem && g_api->GuiIsShown(g_radialMenuItem) != 0);
}

static ImVec4 mat4_mul_vec4(const float* m, ImVec4 v) {
    ImVec4 out;
    out.x = m[0] * v.x + m[1] * v.y + m[2] * v.z + m[3] * v.w;
    out.y = m[4] * v.x + m[5] * v.y + m[6] * v.z + m[7] * v.w;
    out.z = m[8] * v.x + m[9] * v.y + m[10] * v.z + m[11] * v.w;
    out.w = m[12] * v.x + m[13] * v.y + m[14] * v.z + m[15] * v.w;
    return out;
}

static bool project_world_to_screen(void* gameClient, Vec3 worldPos, ImVec2 displaySize, ImVec2* outScreen) {
    if (!gameClient || !outScreen || g_offGameClientCamera < 0 || g_offCameraMatView < 0 || g_offCameraMatProj < 0) {
        return false;
    }
    const uint8_t* cam = (const uint8_t*)gameClient + g_offGameClientCamera;
    const float* matView = (const float*)(cam + g_offCameraMatView);
    const float* matProj = (const float*)(cam + g_offCameraMatProj);

    ImVec4 wPos = { worldPos.x, worldPos.y, worldPos.z, 1.0f };
    ImVec4 viewPos = mat4_mul_vec4(matView, wPos);
    ImVec4 clipPos = mat4_mul_vec4(matProj, viewPos);
    if (clipPos.w <= 0.05f) return false;

    float invW = 1.0f / clipPos.w;
    float ndcX = clipPos.x * invW;
    float ndcY = clipPos.y * invW;
    if (ndcX < -1.2f || ndcX > 1.2f || ndcY < -1.2f || ndcY > 1.2f) return false;

    outScreen->x = (ndcX + 1.0f) * 0.5f * displaySize.x;
    outScreen->y = (1.0f - ndcY) * 0.5f * displaySize.y;
    return true;
}

static void draw_diamond_on_human_rim(void* gameClient, void* dl, ImVec2 displaySize, float scale,
                                      const void* targetHuman, float dirX, float dirY,
                                      uint32_t colBevel, uint32_t colFill) {
    if (!targetHuman) return;

    const Vec3* origin = (const Vec3*)((const uint8_t*)targetHuman + g_offEntityOrigin);
    Vec3 ringWorldCenter = { origin->x, origin->y + 0.05f, origin->z };
    ImVec2 ringCenter = { 0.0f, 0.0f };
    if (!project_world_to_screen(gameClient, ringWorldCenter, displaySize, &ringCenter)) return;

    const float ringWorldR = 0.56f;
    ImVec2 pX = { 0.0f, 0.0f };
    ImVec2 pZ = { 0.0f, 0.0f };
    float ringPx = 0.0f;
    int samples = 0;
    Vec3 worldPlusX = { origin->x + ringWorldR, origin->y + 0.05f, origin->z };
    Vec3 worldPlusZ = { origin->x, origin->y + 0.05f, origin->z + ringWorldR };
    if (project_world_to_screen(gameClient, worldPlusX, displaySize, &pX)) {
        float dx = pX.x - ringCenter.x;
        float dy = pX.y - ringCenter.y;
        ringPx += sqrtf(dx * dx + dy * dy);
        samples++;
    }
    if (project_world_to_screen(gameClient, worldPlusZ, displaySize, &pZ)) {
        float dx = pZ.x - ringCenter.x;
        float dy = pZ.y - ringCenter.y;
        ringPx += sqrtf(dx * dx + dy * dy);
        samples++;
    }
    if (samples > 0) {
        ringPx /= (float)samples;
    } else {
        ringPx = 38.0f * scale;
    }
    if (ringPx < 16.0f * scale) ringPx = 16.0f * scale;

    ImVec2 center;
    center.x = ringCenter.x + ringPx * dirX;
    center.y = ringCenter.y + ringPx * dirY;

    float indScale = clamp_f(g_optIndicatorScale, IND_SCALE_MIN, IND_SCALE_MAX);
    float r = ringPx * 0.095f * indScale;
    float minDiag = 3.0f * scale * indScale;
    float maxDiag = 6.0f * scale * indScale;
    if (r < minDiag) r = minDiag;
    if (r > maxDiag) r = maxDiag;

    float innerR = r - (0.75f * scale);
    if (innerR < 1.5f) innerR = r * 0.78f;

    ImVec2 outerPts[4] = {
        { center.x, center.y - r },
        { center.x + r, center.y },
        { center.x, center.y + r },
        { center.x - r, center.y },
    };
    ImVec2 innerPts[4] = {
        { center.x, center.y - innerR },
        { center.x + innerR, center.y },
        { center.x, center.y + innerR },
        { center.x - innerR, center.y },
    };
    ImVec2 shadowPts[4];
    float shOff = 0.7f * scale;
    for (int i = 0; i < 4; ++i) {
        shadowPts[i].x = outerPts[i].x;
        shadowPts[i].y = outerPts[i].y + shOff;
    }

    const uint32_t colOutline = RU_COL32(2, 3, 4, 255);
    g_fnDrawAddConvexPolyFilled(dl, shadowPts, 4, RU_COL32(0, 0, 0, 110));
    g_fnDrawAddConvexPolyFilled(dl, outerPts, 4, colBevel);
    g_fnDrawAddConvexPolyFilled(dl, innerPts, 4, colFill);
    g_fnDrawAddPolyline(dl, outerPts, 4, colOutline, g_imguiDrawFlagsClosed, 0.9f * scale);
}

static bool is_replay_cinematic_mode(void) {
    if (!is_replay_active()) return false;
    if (!g_ppRenderer || !*g_ppRenderer ||
        g_offRendererRenderOptions < 0 || g_offRenderOptionsPlans < 0) {
        return false;
    }
    const uint8_t* ren = (const uint8_t*)(*g_ppRenderer);
    uint8_t plans = *(const uint8_t*)(ren + g_offRendererRenderOptions + g_offRenderOptionsPlans);
    return plans == 0;
}

static void draw_keep_ready_indicators(void* gameClient) {
    if (!gameClient || !g_krHudAvailable || is_replay_cinematic_mode()) return;
    if (!g_optShowKeepReadyIndicator && !g_optShowCantIndicator) return;

    void* gameGui = g_ppGameGUI ? *g_ppGameGUI : NULL;
    if (gameGui && g_fnIsAnyMenuOpened && g_fnIsAnyMenuOpened(gameGui)) return;
    if (is_radial_menu_open()) return;

    const void* krHumans[MAX_TRACKED_UNITS];
    int krCount = 0;
    const void* cantHumans[MAX_TRACKED_UNITS];
    int cantCount = 0;

    for (int i = 0; i < g_unitCount; ++i) {
        TrackedUnit* u = &g_units[i];
        void* h = pool_lookup_human(gameClient, u->entityId);
        if (!h || !is_friendly_human(h) || !is_human_alive(h)) continue;
        if (g_optShowKeepReadyIndicator && krCount < MAX_TRACKED_UNITS &&
            is_keep_ready_active_for_human(h, u)) {
            krHumans[krCount++] = h;
        }
        if (g_optShowCantIndicator && cantCount < MAX_TRACKED_UNITS &&
            is_canted_aim_active_for_human(h)) {
            cantHumans[cantCount++] = h;
        }
    }
    if (krCount == 0 && cantCount == 0) return;

    void* ctx = g_ppImGuiCtx ? *g_ppImGuiCtx : NULL;
    if (!ctx) return;

    const ImVec2* displaySizePtr = (const ImVec2*)((const uint8_t*)ctx + g_offImGuiCtxIO + g_offImGuiIODisplaySize);
    ImVec2 displaySize = *displaySizePtr;
    if (displaySize.x <= 1.0f || displaySize.y <= 1.0f) return;

    float scale = displaySize.y / 1080.0f;
    if (scale < 0.75f) scale = 0.75f;
    if (scale > 1.75f) scale = 1.75f;

    /* 8-o'clock crimson diamond = Keep Ready; 4-o'clock cyan diamond = Canted Aim active */
    const uint32_t krBevel   = RU_COL32(255,  18,  18, 255);
    const uint32_t krFill    = RU_COL32(215,   4,   4, 255);
    const uint32_t cantBevel = RU_COL32( 90, 235, 255, 255);
    const uint32_t cantFill  = RU_COL32(  8, 175, 215, 255);

    if (g_igBegin("##KeepReadyHUD", NULL, g_imguiOverlayFlags)) {
        void* win = *(void**)((uint8_t*)ctx + g_offImGuiCtxCurrentWin);
        if (win) {
            void* dl = *(void**)((uint8_t*)win + g_offImGuiWinDrawList);
            if (dl) {
                ImVec2 clipMin = { 0.0f, 0.0f };
                g_fnDrawPushClipRect(dl, clipMin, displaySize, false);
                for (int i = 0; i < krCount; ++i) {
                    draw_diamond_on_human_rim(gameClient, dl, displaySize, scale,
                                              krHumans[i], -0.82f, +0.57f, krBevel, krFill);
                }
                for (int i = 0; i < cantCount; ++i) {
                    draw_diamond_on_human_rim(gameClient, dl, displaySize, scale,
                                              cantHumans[i], +0.82f, +0.57f, cantBevel, cantFill);
                }
                g_fnDrawPopClipRect(dl);
            }
        }
    }
    g_igEnd();
}

static void on_frame(const DK2ML_Event* ev, void* user) {
    (void)user;
    bool replaying = is_replay_active();
    if (!ev || (ev->newState != g_gameStateRunning && !replaying)) {
        g_prevCycleDown        = false;
        g_prevCycleComboDown   = false;
        g_prevGCycleDown       = false;
        g_prevGCycleComboDown  = false;
        g_prevPanelDown        = false;
        g_prevPanelComboDown   = false;
        g_prevKeepDown         = false;
        g_prevKeepComboDown    = false;
        g_prevKeepAllDown      = false;
        g_prevKeepAllComboDown = false;
        g_prevCantDown         = false;
        g_prevCantComboDown    = false;
        g_prevCantAllDown      = false;
        g_prevCantAllComboDown = false;
        g_prevCtrlDown         = false;
        g_prevShiftDown        = false;
        g_prevAltDown          = false;
        return;
    }
    g_inMission = true;

    void* gameClient = ev->gameClient ? ev->gameClient : (g_ppGameClient ? *g_ppGameClient : NULL);
    if (!gameClient) return;

    ULONGLONG now = GetTickCount64();
    if (g_unitCount == 0 || (now - g_lastPoolScanMs) >= 500ULL) {
        g_lastPoolScanMs = now;
        scan_friendly_units_from_pool(gameClient);
    }

    if (replaying) {
        replay_playback_tick(gameClient);
    } else {
        keep_ready_live_tick(gameClient);
        replay_record_tick(gameClient);
        coop_sync_broadcast_owned(gameClient, false);
        coop_tick_send();
    }

    bool focused = (g_api->IsGameFocused && g_api->IsGameFocused() != 0);
    bool menuOpen = (g_api->IsGameMenuOpen && g_api->IsGameMenuOpen() != 0);

    if (focused && !menuOpen && !replaying) {
        bool ctrlDown  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shiftDown = (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0;
        bool altDown   = (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0;
        bool ctrlJustDown  = ctrlDown  && !g_prevCtrlDown;
        bool shiftJustDown = shiftDown && !g_prevShiftDown;
        bool altJustDown   = altDown   && !g_prevAltDown;

        if (eval_hotkey_combo(g_optCycleVk, g_optCycleMod,
                              ctrlDown, shiftDown, altDown, ctrlJustDown, shiftJustDown, altJustDown,
                              &g_prevCycleDown, &g_prevCycleComboDown)) {
            cycle_selected_unit_stance();
        }

        if (eval_hotkey_combo(g_optGlobalCycleVk, g_optGlobalCycleMod,
                              ctrlDown, shiftDown, altDown, ctrlJustDown, shiftJustDown, altJustDown,
                              &g_prevGCycleDown, &g_prevGCycleComboDown)) {
            cycle_global_stance();
        }

        if (eval_hotkey_combo(g_optPanelVk, g_optPanelMod,
                              ctrlDown, shiftDown, altDown, ctrlJustDown, shiftJustDown, altJustDown,
                              &g_prevPanelDown, &g_prevPanelComboDown)) {
            g_optShowPanel = !g_optShowPanel;
            save_settings();
        }

        if (eval_hotkey_combo(g_optKeepReadyVk, g_optKeepReadyMod,
                              ctrlDown, shiftDown, altDown, ctrlJustDown, shiftJustDown, altJustDown,
                              &g_prevKeepDown, &g_prevKeepComboDown)) {
            toggle_keep_ready_hotkey();
        }

        if (eval_hotkey_combo(g_optKeepReadyAllVk, g_optKeepReadyAllMod,
                              ctrlDown, shiftDown, altDown, ctrlJustDown, shiftJustDown, altJustDown,
                              &g_prevKeepAllDown, &g_prevKeepAllComboDown)) {
            toggle_all_units_keep_ready_hotkey();
        }

        if (eval_hotkey_combo(g_optCantVk, g_optCantMod,
                              ctrlDown, shiftDown, altDown, ctrlJustDown, shiftJustDown, altJustDown,
                              &g_prevCantDown, &g_prevCantComboDown)) {
            toggle_cant_aim_hotkey();
        }

        if (eval_hotkey_combo(g_optCantAllVk, g_optCantAllMod,
                              ctrlDown, shiftDown, altDown, ctrlJustDown, shiftJustDown, altJustDown,
                              &g_prevCantAllDown, &g_prevCantAllComboDown)) {
            toggle_all_units_cant_aim_hotkey();
        }

        g_prevCtrlDown  = ctrlDown;
        g_prevShiftDown = shiftDown;
        g_prevAltDown   = altDown;
    } else {
        g_prevCycleDown        = false;
        g_prevCycleComboDown   = false;
        g_prevGCycleDown       = false;
        g_prevGCycleComboDown  = false;
        g_prevPanelDown        = false;
        g_prevPanelComboDown   = false;
        g_prevKeepDown         = false;
        g_prevKeepComboDown    = false;
        g_prevKeepAllDown      = false;
        g_prevKeepAllComboDown = false;
        g_prevCantDown         = false;
        g_prevCantComboDown    = false;
        g_prevCantAllDown      = false;
        g_prevCantAllComboDown = false;
        g_prevCtrlDown         = false;
        g_prevShiftDown        = false;
        g_prevAltDown          = false;
    }

    draw_keep_ready_indicators(gameClient);
    draw_in_mission_panel(gameClient);
}

/* --- Modloader Options UI --- */

static void on_option_changed(const DK2ML_Option* opt, void* user) {
    (void)opt;
    (void)user;
    g_optAnimSpeed     = clamp_anim_speed(g_optAnimSpeed);
    g_optReadyDelaySec = clamp_ready_delay(g_optReadyDelaySec);
    g_optAimHoldSec    = clamp_f(g_optAimHoldSec, AIM_HOLD_MIN_SEC, AIM_HOLD_MAX_SEC);
    g_optTeammateRange = clamp_f(g_optTeammateRange, TEAMMATE_RANGE_MIN, TEAMMATE_RANGE_MAX);
    g_optWallFoldDist  = clamp_f(g_optWallFoldDist, WALL_FOLD_MIN_DIST, WALL_FOLD_MAX_DIST);
    g_optIndicatorScale = clamp_f(g_optIndicatorScale, IND_SCALE_MIN, IND_SCALE_MAX);
    save_settings();
    apply_anim_speed_to_clips();
    g_coopForceBroadcast = true;
    if (g_inMission) {
        refresh_all_tracked_units();
    }
}

static void on_keep_ready_all_on_clicked(const DK2ML_Option* opt, void* user) {
    (void)opt;
    (void)user;
    set_all_units_keep_ready(true);
}

static void on_keep_ready_all_off_clicked(const DK2ML_Option* opt, void* user) {
    (void)opt;
    (void)user;
    set_all_units_keep_ready(false);
}

static void on_cant_all_on_clicked(const DK2ML_Option* opt, void* user) {
    (void)opt;
    (void)user;
    set_all_units_cant_aim(true);
}

static void on_cant_all_off_clicked(const DK2ML_Option* opt, void* user) {
    (void)opt;
    (void)user;
    set_all_units_cant_aim(false);
}

static void on_reset_units_clicked(const DK2ML_Option* opt, void* user) {
    (void)opt;
    (void)user;
    for (int i = 0; i < g_unitCount; ++i) {
        g_units[i].stance = STANCE_INHERIT;
        g_units[i].keepReadyMode = -1;
        g_units[i].tacSprintMode = -1;
        g_units[i].meleeStyleMode = -1;
        g_units[i].cantAimMode = CANT_INHERIT;
    }
    if (g_iniPath[0] != L'\0') {
        WritePrivateProfileSectionW(L"Units", L"", g_iniPath);
        WritePrivateProfileSectionW(L"KeepReady", L"", g_iniPath);
        WritePrivateProfileSectionW(L"TacSprint", L"", g_iniPath);
        WritePrivateProfileSectionW(L"MeleeStyle", L"", g_iniPath);
        WritePrivateProfileSectionW(L"CantAim", L"", g_iniPath);
    }
    g_coopForceBroadcast = true;
    if (g_inMission) {
        refresh_all_tracked_units();
    }
}

static void add_option_header(const char* title) {
    DK2ML_Option h;
    memset(&h, 0, sizeof(h));
    h.structSize = sizeof(h);
    h.type = DK2ML_OPTION_HEADER;
    h.label = title;
    g_api->AddOption(&h);
}

static void register_options(void) {
    if (!g_api || !g_api->AddOption) return;

    DK2ML_Option o;

    add_option_header("[ 1 ] General & Relaxed Low Ready  (Tip: Press K or Esc button in-game)");

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Enable Ready Up";
    o.tooltip = "Turn all friendly stance, canted aim, and tactical sprint animations on or off.";
    o.value = &g_optMasterEnabled;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Relaxed Low Ready (Out of Combat)";
    o.tooltip = "Slightly lower weapons while moving or holding without a target, then snap up to shoot.";
    o.value = &g_optDepressedLowReady;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "Applies To";
    o.tooltip = "Choose whether Relaxed Low Ready affects rifles, pistols, or both.";
    o.value = &g_optDepressedTarget;
    o.choices = kDepressedTargetLabels;
    o.choiceCount = 3;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Raise Sights on Look-At / Pie Orders";
    o.tooltip = "When ON, Look-At and Pie orders raise sights immediately instead of staying in Low Ready.";
    o.value = &g_optLookAtRaisesAim;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_FLOAT;
    o.label = "Stay Aiming After Combat";
    o.tooltip = "How long an operator stays aimed after firing or losing sight of an enemy.";
    o.value = &g_optAimHoldSec;
    o.min = AIM_HOLD_MIN_SEC;
    o.max = AIM_HOLD_MAX_SEC;
    o.format = "%.1f s";
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    add_option_header("[ 2 ] Teammate & Wall Muzzle Safety");

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Avoid Pointing at Teammates";
    o.tooltip = "Automatically pull the muzzle into a safe stance when a standing teammate steps in front.";
    o.value = &g_optTeammateHighReady;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_FLOAT;
    o.label = "Teammate Safety Range";
    o.tooltip = "How far ahead to check for teammates standing in your line of fire.";
    o.value = &g_optTeammateRange;
    o.min = TEAMMATE_RANGE_MIN;
    o.max = TEAMMATE_RANGE_MAX;
    o.format = "%.1f m";
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "Teammate Safety Stance";
    o.tooltip = "Which safe stance to use when a teammate is directly in front of your muzzle.";
    o.value = &g_optTeammateStance;
    o.choices = kTeammateStanceLabels;
    o.choiceCount = 3;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Ignore Crouched Teammates";
    o.tooltip = "Keep aiming normally over crouched teammates instead of pulling the weapon back.";
    o.value = &g_optIgnoreCrouchedTm;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Auto-Fold Weapon Near Walls";
    o.tooltip = "Automatically pull the weapon into a compact stance when standing right against a wall.";
    o.value = &g_optWallAutoFold;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_FLOAT;
    o.label = "Wall Auto-Fold Distance";
    o.tooltip = "How close a wall must be in front of the operator to fold the weapon.";
    o.value = &g_optWallFoldDist;
    o.min = WALL_FOLD_MIN_DIST;
    o.max = WALL_FOLD_MAX_DIST;
    o.format = "%.2f m";
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    add_option_header("[ 3 ] Compressed Stances, Sprint & Melee");

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "Primary / SMG Compact Stance";
    o.tooltip = "Stance used for rifles and SMGs near walls, teammates, or when Keep Ready is active.";
    o.value = &g_optGlobalPrimary;
    o.choices = kPrimaryStanceLabels;
    o.choiceCount = 4;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "Pistol Compact Stance";
    o.tooltip = "Stance used for handguns near walls or while Keep Ready is active (shields stay normal).";
    o.value = &g_optGlobalPistol;
    o.choices = kPistolStanceLabels;
    o.choiceCount = 3;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Tactical Sprint (Global)";
    o.tooltip = "Raise the weapon one-handed while sprinting. Can also be set per unit in-game.";
    o.value = &g_optTacSprintGlob;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "Melee Style (Global)";
    o.tooltip = "Use vanilla melee or stance-matched muzzle strikes. Can also be set per unit in-game.";
    o.value = &g_optMeleeStyle;
    o.choices = kMeleeStyleLabels;
    o.choiceCount = 2;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_FLOAT;
    o.label = "Animation Speed";
    o.tooltip = "Speed multiplier for Ready Up stances and transitions (1.00x = normal speed).";
    o.value = &g_optAnimSpeed;
    o.min = ANIM_SPEED_MIN;
    o.max = ANIM_SPEED_MAX;
    o.format = "%.2fx";
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    add_option_header("[ 4 ] Keep Ready (Hold Stance Until Contact)");

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Keep Ready Until Contact (Global)";
    o.tooltip = "Hold the compact stance while moving or waiting until an enemy is spotted.";
    o.value = &g_optKeepReadyGlob;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_FLOAT;
    o.label = "Return to Ready Delay";
    o.tooltip = "How long to stay aimed after combat ends before returning to the Keep Ready stance.";
    o.value = &g_optReadyDelaySec;
    o.min = READY_DELAY_MIN_SEC;
    o.max = READY_DELAY_MAX_SEC;
    o.format = "%.1f s";
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Show Keep Ready Marker";
    o.tooltip = "Show a small red diamond on the selection ring of operators with Keep Ready active.";
    o.value = &g_optShowKeepReadyIndicator;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BUTTON;
    o.label = "Keep Ready: All ON";
    o.tooltip = "Turn Keep Ready ON for every friendly operator at once.";
    o.onChange = on_keep_ready_all_on_clicked;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BUTTON;
    o.label = "Keep Ready: All OFF";
    o.tooltip = "Turn Keep Ready OFF for every friendly operator at once.";
    o.onChange = on_keep_ready_all_off_clicked;
    g_api->AddOption(&o);

    add_option_header("[ 5 ] Canted Aim & HUD Indicators");

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "Canted Aim Mode (Global)";
    o.tooltip = "Tilt rifles inward for laser/NVG aiming. Choose Off, Auto, or Always On.";
    o.value = &g_optGlobalCantMode;
    o.choices = kCantModeLabels;
    o.choiceCount = 3;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "Canted Non-Aiming Pose";
    o.tooltip = "Choose whether canted operators lower the gun out of combat or stay level while canted.";
    o.value = &g_optCantPriority;
    o.choices = kCantPriorityLabels;
    o.choiceCount = 2;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "Auto-Cant Condition";
    o.tooltip = "Choose when Auto Canted Aim turns on (NVG view, night maps, NVG equipped, or Off).";
    o.value = &g_optCantAutoTrigger;
    o.choices = kCantAutoTriggerLabels;
    o.choiceCount = 5;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Show Canted Aim Marker";
    o.tooltip = "Show a small cyan diamond on the selection ring of operators using Canted Aim.";
    o.value = &g_optShowCantIndicator;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_FLOAT;
    o.label = "HUD Marker Size";
    o.tooltip = "Scale the size of the Keep Ready and Canted Aim ring markers.";
    o.value = &g_optIndicatorScale;
    o.min = IND_SCALE_MIN;
    o.max = IND_SCALE_MAX;
    o.format = "%.2fx";
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BUTTON;
    o.label = "Canted Aim: All Always On";
    o.tooltip = "Set Canted Aim to Always On for every friendly operator at once.";
    o.onChange = on_cant_all_on_clicked;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BUTTON;
    o.label = "Canted Aim: All OFF";
    o.tooltip = "Turn Canted Aim OFF for every friendly operator at once.";
    o.onChange = on_cant_all_off_clicked;
    g_api->AddOption(&o);

    add_option_header("[ 6 ] Hotkeys & In-Game Panel");

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BOOL;
    o.label = "Show In-Game Panel";
    o.tooltip = "Show or hide the live per-unit stance & settings window during missions.";
    o.value = &g_optShowPanel;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_KEY;
    o.label = "Toggle In-Game Panel Key";
    o.tooltip = "Show or hide the live in-game Ready Up panel (default: K).";
    o.value = &g_optPanelVk;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "  -> Modifier";
    o.tooltip = "Optional modifier key to hold with Toggle In-Game Panel.";
    o.value = &g_optPanelMod;
    o.choices = kModifierLabels;
    o.choiceCount = MODIFIER_CHOICE_COUNT;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_KEY;
    o.label = "Cycle Selected Unit Stance";
    o.tooltip = "Cycle the compact stance of the selected operator (default: J).";
    o.value = &g_optCycleVk;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "  -> Modifier";
    o.tooltip = "Optional modifier key to hold with Cycle Selected Unit Stance.";
    o.value = &g_optCycleMod;
    o.choices = kModifierLabels;
    o.choiceCount = MODIFIER_CHOICE_COUNT;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_KEY;
    o.label = "Cycle Global Stance";
    o.tooltip = "Cycle the default compact stance for the whole squad (default: Shift+J).";
    o.value = &g_optGlobalCycleVk;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "  -> Modifier";
    o.tooltip = "Optional modifier key to hold with Cycle Global Stance.";
    o.value = &g_optGlobalCycleMod;
    o.choices = kModifierLabels;
    o.choiceCount = MODIFIER_CHOICE_COUNT;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_KEY;
    o.label = "Toggle Keep Ready (Unit)";
    o.tooltip = "Toggle Keep Ready on the selected operator, or globally if none selected (default: L).";
    o.value = &g_optKeepReadyVk;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "  -> Modifier";
    o.tooltip = "Optional modifier key to hold with Toggle Keep Ready (Unit).";
    o.value = &g_optKeepReadyMod;
    o.choices = kModifierLabels;
    o.choiceCount = MODIFIER_CHOICE_COUNT;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_KEY;
    o.label = "Toggle Keep Ready (All Units)";
    o.tooltip = "Toggle Keep Ready ON or OFF for the entire squad at once.";
    o.value = &g_optKeepReadyAllVk;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "  -> Modifier";
    o.tooltip = "Optional modifier key to hold with Toggle Keep Ready (All Units).";
    o.value = &g_optKeepReadyAllMod;
    o.choices = kModifierLabels;
    o.choiceCount = MODIFIER_CHOICE_COUNT;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_KEY;
    o.label = "Toggle Canted Aim (Unit)";
    o.tooltip = "Toggle Canted Aim on or off for the selected operator only (default: C).";
    o.value = &g_optCantVk;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "  -> Modifier";
    o.tooltip = "Optional modifier key to hold with Toggle Canted Aim (Unit).";
    o.value = &g_optCantMod;
    o.choices = kModifierLabels;
    o.choiceCount = MODIFIER_CHOICE_COUNT;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_KEY;
    o.label = "Toggle Canted Aim (All Units)";
    o.tooltip = "Toggle Canted Aim ON or OFF for the entire squad at once (default: Shift+C).";
    o.value = &g_optCantAllVk;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_CHOICE;
    o.label = "  -> Modifier";
    o.tooltip = "Optional modifier key to hold with Toggle Canted Aim (All Units).";
    o.value = &g_optCantAllMod;
    o.choices = kModifierLabels;
    o.choiceCount = MODIFIER_CHOICE_COUNT;
    o.onChange = on_option_changed;
    g_api->AddOption(&o);

    memset(&o, 0, sizeof(o));
    o.structSize = sizeof(o);
    o.type = DK2ML_OPTION_BUTTON;
    o.label = "Reset All Per-Unit Overrides";
    o.tooltip = "Clear all individual unit overrides so everyone follows the global settings.";
    o.onChange = on_reset_units_clicked;
    g_api->AddOption(&o);

    if (g_api->AddMenuButton) {
        DK2ML_MenuButton mb;
        memset(&mb, 0, sizeof(mb));
        mb.structSize = sizeof(mb);
        mb.icon      = "data/textures/gui/ready_up_stance_normal.tga";
        mb.iconHover = "data/textures/gui/ready_up_stance_hover.tga";
        mb.label     = NULL;
        mb.tooltip   = "Toggle Ready Up per-unit panel";
        mb.onClick   = on_esc_menu_button;
        g_api->AddMenuButton(&mb);
    }
}

/* --- Symbol & offset resolution --- */

static bool req_sym(const char* name, void** out) {
    void* p = g_api->ResolveSymbol(name);
    if (!p) {
        g_api->Log("ERROR: Missing required symbol: %s", name);
        return false;
    }
    *out = p;
    return true;
}

static bool req_field(const char* typeName, const char* fieldName, int32_t* out) {
    int32_t off = g_api->GetFieldOffset(typeName, fieldName);
    if (off < 0) {
        g_api->Log("ERROR: Missing required field: %s::%s", typeName, fieldName);
        return false;
    }
    *out = off;
    return true;
}

static bool resolve_all(void) {
    void* tmp = NULL;
    if (!req_sym("Human_Client::SetPrimaryAnimation", &g_fnSetPrimaryAnim)) return false;
    if (!req_sym("Human_Client::SetSecondaryAnimation", &g_fnSetSecondaryAnim)) return false;
    if (!req_sym("KHM::CAnimationManager::PlayAnimation", &g_fnPlayAnimation)) return false;
    if (!req_sym("KHM::CAnimationManager::GetAnimation", &g_fnGetAnimation)) return false;
    if (!req_sym("Human_Client::OnNewStateReceived", &g_fnOnNewStateReceived)) return false;
    if (!req_sym("g_actualAnimationLibrary", &g_pAnimLibrary)) return false;
    if (!req_sym("g_pGameClient", &tmp)) return false;
    g_ppGameClient = (void**)tmp;
    if (!req_sym("Human_Client::Type", &tmp)) return false;
    g_ppHumanClientType = (void**)tmp;

    tmp = g_api->ResolveSymbol("g_pGameServer");
    if (tmp) g_ppGameServer = (void**)tmp;
    tmp = g_api->ResolveSymbol("Human_Server::Type");
    if (tmp) g_ppHumanServerType = (void**)tmp;

    g_callSetPrimaryAnim = (FnSetPrimaryAnimation)g_fnSetPrimaryAnim;

    tmp = g_api->ResolveSymbol("Human_Client::s_pSelected");
    if (tmp) g_ppSelectedHuman = (void**)tmp;
    tmp = g_api->ResolveSymbol("g_pGameInput");
    if (tmp) g_ppGameInput = (void**)tmp;
    tmp = g_api->ResolveSymbol("GameInput::GetSelectedHuman");
    if (tmp) g_fnGetSelectedHuman = (FnGetSelectedHuman)tmp;

    if (g_api->GetEnumValue("GameClient::eCGameState", "CGAMESTATE_RUNNING", &g_gameStateRunning) != DK2ML_OK) {
        g_api->Log("ERROR: Missing enum GameClient::eCGameState::CGAMESTATE_RUNNING");
        return false;
    }

    if (!req_field("GameCommon", "m_entityPool", &g_offEntityPool)) return false;
    g_offGameCommonTime = g_api->GetFieldOffset("GameCommon", "m_gameTime");
    if (!req_field("Entity_Common", "m_id", &g_offEntityId)) return false;
    g_offEntityTemplate = g_api->GetFieldOffset("Entity_Common", "m_pTemplate");
    if (!req_field("Entity_Common", "m_health", &g_offEntityHealth)) return false;
    if (!req_field("Entity_Common", "m_origin", &g_offEntityOrigin)) return false;
    if (!req_field("Entity_Client", "m_pAnimManager", &g_offEntityAnimMgr)) return false;

    g_offHumanTmplType = g_api->GetFieldOffset("Human_Template", "type");
    if (g_offEntityTemplate >= 0 && g_offHumanTmplType >= 0 &&
        g_api->GetEnumValue("eHumanType", "HUMAN_GOODGUY", &g_humanGoodGuy) == DK2ML_OK) {
        g_goodGuyReady = true;
    }

    if (!req_field("CAnimationLibrary", "m_animations", &g_offAnimLibList)) return false;
    if (!req_field("List<KHM::sAnimationInfo>", "m_list", &g_offAnimListData)) return false;
    if (!req_field("List<KHM::sAnimationInfo>", "m_elements", &g_offAnimListCount)) return false;
    if (!req_field("KHM::sAnimationInfo", "sAnimationName", &g_offAnimInfoName)) return false;
    g_offAnimInfoSpeed     = g_api->GetFieldOffset("KHM::sAnimationInfo", "animationSpeed");
    g_offAnimInfoMoveSpeed = g_api->GetFieldOffset("KHM::sAnimationInfo", "defaultMoveSpeed");
    if (!req_field("HashedString", "m_pString", &g_offHashedStrPtr)) return false;

    g_sizeAnimInfo = g_api->GetTypeSize("KHM::sAnimationInfo");
    if (g_sizeAnimInfo == 0) {
        g_api->Log("ERROR: Failed to resolve sizeof(KHM::sAnimationInfo).");
        return false;
    }

    if (!req_field("KHM::CAnimationManager", "m_lRunningAnimations", &g_offAnimMgrRunning)) return false;
    if (!req_field("List<KHM::sRunningAnimation *>", "m_list", &g_offRunListData)) return false;
    if (!req_field("List<KHM::sRunningAnimation *>", "m_elements", &g_offRunListCount)) return false;
    if (!req_field("KHM::sRunningAnimation", "name", &g_offRunAnimName)) return false;
    g_offRunAnimClipTime    = g_api->GetFieldOffset("KHM::sRunningAnimation", "clipTime");
    g_offRunAnimClipEndTime = g_api->GetFieldOffset("KHM::sRunningAnimation", "clipEndTime");
    g_offRunAnimSpeed       = g_api->GetFieldOffset("KHM::sRunningAnimation", "fSpeed");
    if (!req_field("StaticString<48>", "m_szString", &g_offStaticStrBuf)) return false;
    g_offStaticStrHash  = g_api->GetFieldOffset("StaticString<48>", "m_hash");
    g_offStaticStr32Buf = g_api->GetFieldOffset("StaticString<32>", "m_szString");

    if (!req_field("Human_Client", "m_humanId", &g_offHumanId)) return false;
    g_offHumanIdName = g_api->GetFieldOffset("sHumanId", "name");
    if (!req_field("Human_Client", "m_ownerMask", &g_offHumanOwnerMask)) return false;
    if (!req_field("Human_Client", "m_isControlable", &g_offHumanControlable)) return false;
    g_offHumanMountedId = g_api->GetFieldOffset("Human_Client", "m_mountedWeaponID");
    g_offHumanSuspicion = g_api->GetFieldOffset("Human_Client", "m_suspicion");
    g_offHumanClientAimDir = g_api->GetFieldOffset("Human_Client", "m_aimDirection");
    g_offHumanInDarkness = g_api->GetFieldOffset("Human_Client", "m_isInDarkness");
    g_offHumanHasNvg     = g_api->GetFieldOffset("Human_Client", "m_hasNightVision");
    g_offHumanHasPermNvg = g_api->GetFieldOffset("Human_Client", "m_hasPermanentNightVision");
    g_fnBaseConcealment    = (FnBaseConcealment)g_api->ResolveSymbol("Human_Client::BaseConcealment");
    g_fnCurrentConcealment = (FnCurrentConcealment)g_api->ResolveSymbol("Human_Server::CurrentConcealment");

    /* Optional Roster / Squad name bindings */
    g_pRosterSquads     = g_api->ResolveSymbol("Roster::m_squads");
    g_offListSquadData  = g_api->GetFieldOffset("List<Roster::Squad *>", "m_list");
    g_offListSquadCount = g_api->GetFieldOffset("List<Roster::Squad *>", "m_elements");
    g_offSquadName      = g_api->GetFieldOffset("Roster::Squad", "name");
    g_offSquadNumRoster = g_api->GetFieldOffset("Roster::Squad", "numInRoster");
    g_offSquadRoster    = g_api->GetFieldOffset("Roster::Squad", "roster");
    g_offTrooperId      = g_api->GetFieldOffset("Roster::Trooper", "id");
    g_szRosterTrooper   = g_api->GetTypeSize("Roster::Trooper");
    if (g_pRosterSquads && g_offListSquadData >= 0 && g_offListSquadCount >= 0 &&
        g_offSquadName >= 0 && g_offSquadNumRoster >= 0 && g_offSquadRoster >= 0 &&
        g_offTrooperId >= 0 && g_offHumanIdName >= 0 && g_offStaticStr32Buf >= 0 &&
        g_szRosterTrooper > 0) {
        g_rosterReady = true;
    }

    g_offHumanServerBrain   = g_api->GetFieldOffset("Human_Server", "m_pBrain");
    g_offBrainCurrentTarget = g_api->GetFieldOffset("AI::BrainPlayer", "m_currentTarget");
    g_offStateEqpSlot       = g_api->GetFieldOffset("sHumanState", "equippedItemSlot");
    g_offStateEqpState      = g_api->GetFieldOffset("sHumanState", "equippedItemState");
    g_offStateAimDir        = g_api->GetFieldOffset("sHumanState", "aimDir");
    g_offStateLosBlocker    = g_api->GetFieldOffset("sHumanState", "losBlockerId");
    g_offStateCrouched      = g_api->GetFieldOffset("sHumanState", "crouched");
    g_offStateSprinting     = g_api->GetFieldOffset("sHumanState", "sprinting");
    g_offStateBlindfire     = g_api->GetFieldOffset("sHumanState", "usingBlindfire");
    g_offStateJustFired     = g_api->GetFieldOffset("sHumanState", "justFiredWeapon");
    g_offStateCommand       = g_api->GetFieldOffset("sHumanState", "command");
    g_offEntityAnimSet      = g_api->GetFieldOffset("Entity_Client", "m_pAnimSet");
    g_offAnimSetName        = g_api->GetFieldOffset("sAnimationSet", "name");
    {
        int64_t eMelee = -1;
        if (g_api->GetEnumValue("eHumanCommand", "HUMAN_CMD_MELEE", &eMelee) == DK2ML_OK) {
            g_cmdMelee = (int32_t)eMelee;
        }
    }

    g_offHumanInventory    = g_api->GetFieldOffset("Human_Client", "m_inventory");
    g_offHumanEquippedItem = g_api->GetFieldOffset("Human_Client", "m_pEquippedItem");
    g_offHumanEquippedSlot = g_api->GetFieldOffset("Human_Client", "m_equippedInventorySlot");
    g_offEqpClientItem     = g_api->GetFieldOffset("Equipment_Client", "pItem");
    g_szEquipmentClient    = g_api->GetTypeSize("Equipment_Client");
    g_offEqpTmplType       = g_api->GetFieldOffset("Equipment_Template", "type");
    {
        int64_t ev = -1;
        if (g_api->GetEnumValue("EquipmentType::eType", "FIREARM", &ev) == DK2ML_OK) {
            g_eqpTypeFirearm = (int32_t)ev;
        }
        if (g_api->GetEnumValue("Inventory::eType", "NUM_VALUES", &ev) == DK2ML_OK && ev > 0 && ev <= 64) {
            g_invNumValues = (int32_t)ev;
        }
        if (g_api->GetEnumValue("Inventory::eType", "MOUNTED_GUN", &ev) == DK2ML_OK) {
            g_invMountedGun = (int32_t)ev;
        }
    }
    if (g_offStateEqpSlot >= 0 && g_offHumanEquippedItem >= 0 &&
        g_offEqpTmplType >= 0 && g_eqpTypeFirearm >= 0) {
        g_eqpTypeReady = true;
    }

    /* Wall-barrel raycast bindings (optional; graceful fallback to losBlockerId) */
    tmp = g_api->ResolveSymbol("?RaycastClosestHit@CollisionWorld@@QEBA_NAEBUsRaycastParams@1@AEAUsRaycastResult@1@@Z");
    uint32_t szRayP = g_api->GetTypeSize("CollisionWorld::sRaycastParams");
    uint32_t szRayR = g_api->GetTypeSize("CollisionWorld::sRaycastResult");
    g_offGameCommonColWorld = g_api->GetFieldOffset("GameCommon", "m_pCollisionWorld");
    g_offRayParamsOrigin    = g_api->GetFieldOffset("CollisionWorld::sRaycastParams", "origin");
    g_offRayParamsDir       = g_api->GetFieldOffset("CollisionWorld::sRaycastParams", "unitDir");
    g_offRayParamsDist      = g_api->GetFieldOffset("CollisionWorld::sRaycastParams", "distance");
    g_offRayParamsFlags     = g_api->GetFieldOffset("CollisionWorld::sRaycastParams", "flags");
    g_offRayParamsIgnore    = g_api->GetFieldOffset("CollisionWorld::sRaycastParams", "ignoreEntity");
    g_offRayResultBlocking  = g_api->GetFieldOffset("CollisionWorld::sRaycastResult", "bBlocking");
    if (tmp && szRayP > 0 && szRayP <= RAYCAST_BUF_MAX && szRayR > 0 && szRayR <= RAYCAST_BUF_MAX &&
        g_offGameCommonColWorld >= 0 && g_offRayParamsOrigin >= 0 && g_offRayParamsDir >= 0 &&
        g_offRayParamsDist >= 0 && g_offRayParamsFlags >= 0 && g_offRayParamsIgnore >= 0 &&
        g_offRayResultBlocking >= 0 &&
        g_api->GetEnumValue("eCollisionFlags", "COL_VISION_BLOCK", &g_colVisionBlock) == DK2ML_OK) {
        g_fnRaycastClosestHit = (FnRaycastClosestHit)tmp;
        g_raycastReady = true;
    }

    /* Optional Co-op sync bindings */
    g_fnNetProcessCommand      = g_api->ResolveSymbol("?Net_ProcessCommand@GameClient@@AEAAXW4eServerCommand@@IAEBVBitPacker@@D@Z");
    g_fnNetSendChatMessage     = (FnNetSendChatMessage)g_api->ResolveSymbol("?Net_SendChatMessage@GameClient@@AEAAXPEBD@Z");
    g_fnCanLocalClientControl  = (FnCanLocalClientControl)g_api->ResolveSymbol("Human_Client::Net_CanLocalClientControl");
    g_offGameClientServer      = g_api->GetFieldOffset("GameClient", "m_server");
    g_offGcServerState         = g_api->GetFieldOffset("GameClient::Server", "state");
    g_offGameClientChatMsgs    = g_api->GetFieldOffset("GameClient", "m_chatMsgs");
    g_offGameClientNumChatMsgs = g_api->GetFieldOffset("GameClient", "m_numChatMsgs");
    g_offChatMsgTxt            = g_api->GetFieldOffset("GameClient::MultiplayerChatMsg", "txt");
    g_offGameServerClients     = g_api->GetFieldOffset("GameServer", "m_clients");
    g_offServerClientState     = g_api->GetFieldOffset("sClient", "state");
    g_szChatMsg                = g_api->GetTypeSize("GameClient::MultiplayerChatMsg");
    g_szServerClient           = g_api->GetTypeSize("sClient");
    if (g_fnNetProcessCommand && g_fnNetSendChatMessage && g_fnCanLocalClientControl &&
        g_offGameClientServer >= 0 && g_offGcServerState >= 0 &&
        g_offGameClientChatMsgs >= 0 && g_offGameClientNumChatMsgs >= 0 && g_offChatMsgTxt >= 0 &&
        g_offGameServerClients >= 0 && g_offServerClientState >= 0 &&
        g_szChatMsg > 0 && g_szServerClient > 0) {
        g_coopSyncReady = true;
    }

    int64_t eGuarded = -1, eG2R = -1, eReadied = -1, eR2G = -1, eR2F = -1, eFiring = -1;
    if (g_offStateEqpState >= 0 &&
        g_api->GetEnumValue("eEquipmentState", "FIREARM_STATE_GUARDED", &eGuarded) == DK2ML_OK &&
        g_api->GetEnumValue("eEquipmentState", "FIREARM_STATE_GUARDED_TO_READIED", &eG2R) == DK2ML_OK &&
        g_api->GetEnumValue("eEquipmentState", "FIREARM_STATE_READIED", &eReadied) == DK2ML_OK &&
        g_api->GetEnumValue("eEquipmentState", "FIREARM_STATE_READIED_TO_GUARDED", &eR2G) == DK2ML_OK &&
        g_api->GetEnumValue("eEquipmentState", "FIREARM_STATE_READIED_TO_FIRING", &eR2F) == DK2ML_OK &&
        g_api->GetEnumValue("eEquipmentState", "FIREARM_STATE_FIRING", &eFiring) == DK2ML_OK) {
        g_eqpFirearmGuarded          = (int32_t)eGuarded;
        g_eqpFirearmGuardedToReadied = (int32_t)eG2R;
        g_eqpFirearmReadied          = (int32_t)eReadied;
        g_eqpFirearmReadiedToGuarded = (int32_t)eR2G;
        g_eqpFirearmReadiedToFiring  = (int32_t)eR2F;
        g_eqpFirearmFiring           = (int32_t)eFiring;
        g_keepReadySymbolsOk         = true;
    } else {
        g_api->Log("WARN: eEquipmentState enum incomplete; Keep Ready Until Contact disabled.");
    }

    /* Optional slung multi-part weapon attachment repair bindings */
    g_fnSetInventory              = g_api->ResolveSymbol("Human_Client::SetInventory");
    g_fnUpdateTransforms          = g_api->ResolveSymbol("KHM::CAnimationManager::UpdateTransforms");
    g_callGetSkelNodeForRo        = (FnGetSkelNodeForRo)g_api->ResolveSymbol("Entity_Client::GetSkeletonNodeIdForRenderObject");
    g_callAddAttachmentToSkeleton = (FnAddAttachmentToSkel)g_api->ResolveSymbol("Entity_Client::AddAttachmentToSkeleton");
    g_callChangeParentForNode     = (FnChangeParentForNode)g_api->ResolveSymbol("KHM::sSkeleton::ChangeParentForNode");
    g_callMat34Mul                = (FnMat34Mul)g_api->ResolveSymbol("Matrix3x4::Multiply");
    tmp = g_api->ResolveSymbol("g_pRenderer");
    if (tmp) g_ppRenderer = (void**)tmp;

    g_offEntityRenderObjs = g_api->GetFieldOffset("Entity_Client", "m_renderObjects");
    g_offListU32Data      = g_api->GetFieldOffset("List<unsigned int>", "m_list");
    g_offListU32Count     = g_api->GetFieldOffset("List<unsigned int>", "m_elements");
    g_offRendererRoPool   = g_api->GetFieldOffset("GameRenderer", "m_renderObjectsPool");
    g_offRendererRenderOptions = g_api->GetFieldOffset("GameRenderer", "m_renderOptions");
    g_offRenderOptionsPlans    = g_api->GetFieldOffset("GameRenderer::sRenderOptions", "plans");
    g_offRenderOptionsNvg      = g_api->GetFieldOffset("GameRenderer::sRenderOptions", "nvg");
    g_offListRoData       = g_api->GetFieldOffset("List<sRenderObject>", "m_list");
    g_offListRoCount      = g_api->GetFieldOffset("List<sRenderObject>", "m_elements");
    g_szRenderObject      = g_api->GetTypeSize("sRenderObject");
    g_offRoAttachToNode   = g_api->GetFieldOffset("sRenderObject", "attachToNode");
    g_offRoTemplate       = g_api->GetFieldOffset("sRenderObject", "pTemplate");
    g_offRoTmplAttachSlot = g_api->GetFieldOffset("sRenderObject_Template", "attachSlot");
    g_offAnimMgrSkeleton  = g_api->GetFieldOffset("KHM::CAnimationManager", "m_skeleton");
    g_offSkelNumNodes     = g_api->GetFieldOffset("KHM::sSkeleton", "numNodes");
    g_offSkelAttachments  = g_api->GetFieldOffset("KHM::sSkeleton", "lAttachments");
    g_offListSkelData     = g_api->GetFieldOffset("List<KHM::sSkeletonNode>", "m_list");
    g_offListSkelCount    = g_api->GetFieldOffset("List<KHM::sSkeletonNode>", "m_elements");
    g_szSkeletonNode      = g_api->GetTypeSize("KHM::sSkeletonNode");
    g_offNodeMatLocal     = g_api->GetFieldOffset("KHM::sSkeletonNode", "matLocal");
    g_offNodeMatGlobal    = g_api->GetFieldOffset("KHM::sSkeletonNode", "matGlobal");
    g_offNodeName         = g_api->GetFieldOffset("KHM::sSkeletonNode", "sNodeName");
    g_offNodeParentId     = g_api->GetFieldOffset("KHM::sSkeletonNode", "iParentBoneId");
    g_offNodeParentPtr    = g_api->GetFieldOffset("KHM::sSkeletonNode", "pParent");

    if (g_fnUpdateTransforms && g_callMat34Mul && g_offAnimMgrSkeleton >= 0 &&
        g_offSkelAttachments >= 0 && g_offListSkelData >= 0 && g_offListSkelCount >= 0 &&
        g_szSkeletonNode > 0 && g_offNodeMatLocal >= 0 && g_offNodeMatGlobal >= 0 &&
        g_offNodeParentPtr >= 0) {
        g_topoFixReady = true;
    }
    if (g_fnSetInventory && g_callGetSkelNodeForRo && g_callChangeParentForNode && g_ppRenderer &&
        g_offEntityRenderObjs >= 0 && g_offListU32Data >= 0 && g_offListU32Count >= 0 &&
        g_offRendererRoPool >= 0 && g_offListRoData >= 0 && g_offListRoCount >= 0 &&
        g_szRenderObject > 0 && g_offRoAttachToNode >= 0 && g_offAnimMgrSkeleton >= 0 &&
        g_offSkelNumNodes >= 0 && g_offSkelAttachments >= 0 &&
        g_offListSkelData >= 0 && g_offListSkelCount >= 0 && g_szSkeletonNode > 0 &&
        g_offNodeParentId >= 0) {
        g_attachFixReady = true;
    }

    /* Optional ImGui panel symbols */
    void* pCtx = g_api->ResolveSymbol("GImGui");
    void* pBegin = g_api->ResolveSymbol("ImGui::Begin");
    void* pEnd = g_api->ResolveSymbol("ImGui::End");
    void* pText = g_api->ResolveSymbol("ImGui::Text");
    void* pBtn = g_api->ResolveSymbol("ImGui::Button");
    void* pSame = g_api->ResolveSymbol("ImGui::SameLine");
    void* pSep = g_api->ResolveSymbol("ImGui::Separator");
    void* pChk = g_api->ResolveSymbol("ImGui::Checkbox");
    void* pTextCol = g_api->ResolveSymbol("ImGui::TextColored");
    void* pSlider = g_api->ResolveSymbol("ImGui::SliderScalar");
    g_igPushStyleCol = (FnImGuiPushStyleColorU32)g_api->ResolveSymbol("?PushStyleColor@ImGui@@YAXHI@Z");
    g_igPopStyleCol  = (FnImGuiPopStyleColor)g_api->ResolveSymbol("?PopStyleColor@ImGui@@YAXH@Z");
    g_igPushStyleVar = (FnImGuiPushStyleVarFloat)g_api->ResolveSymbol("?PushStyleVar@ImGui@@YAXHM@Z");
    g_igPopStyleVar  = (FnImGuiPopStyleVar)g_api->ResolveSymbol("?PopStyleVar@ImGui@@YAXH@Z");

    #define RESOLVE_IG_ENUM(etype, ename, dst) do { int64_t _v = -1; if (g_api->GetEnumValue(etype, ename, &_v) == DK2ML_OK) (dst) = (int32_t)_v; } while (0)
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_Text",            g_igColText);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_WindowBg",        g_igColWinBg);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_Border",          g_igColBorder);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_TitleBg",         g_igColTitleBg);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_TitleBgActive",   g_igColTitleBgAct);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_TitleBgCollapsed",g_igColTitleBgCol);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_FrameBg",         g_igColFrameBg);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_FrameBgHovered",  g_igColFrameBgHov);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_FrameBgActive",   g_igColFrameBgAct);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_CheckMark",       g_igColCheckMark);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_SliderGrab",      g_igColSliderGrab);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_SliderGrabActive",g_igColSliderAct);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_Button",          g_igColBtn);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_ButtonHovered",   g_igColBtnHov);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_ButtonActive",    g_igColBtnAct);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_Separator",       g_igColSep);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_ScrollbarBg",     g_igColScrollBg);
    RESOLVE_IG_ENUM("ImGuiCol_", "ImGuiCol_ScrollbarGrab",   g_igColScrollGrab);
    RESOLVE_IG_ENUM("ImGuiStyleVar_", "ImGuiStyleVar_WindowRounding",   g_igVarWinRnd);
    RESOLVE_IG_ENUM("ImGuiStyleVar_", "ImGuiStyleVar_FrameRounding",    g_igVarFrameRnd);
    RESOLVE_IG_ENUM("ImGuiStyleVar_", "ImGuiStyleVar_GrabRounding",     g_igVarGrabRnd);
    RESOLVE_IG_ENUM("ImGuiStyleVar_", "ImGuiStyleVar_WindowBorderSize", g_igVarWinBorder);
    RESOLVE_IG_ENUM("ImGuiStyleVar_", "ImGuiStyleVar_FrameBorderSize",  g_igVarFrameBorder);
    #undef RESOLVE_IG_ENUM

    /* Optional self-contained Look-At / Strafe / Slice-the-Pie detection */
    tmp = g_api->ResolveSymbol("ActionWP_Client::Type");
    if (tmp) g_ppActionWpClientType = (void**)tmp;
    g_offHumanServerActionWaypoints = g_api->GetFieldOffset("Human_Server", "m_actionWaypoints");
    g_offHumanServerLookLockOwner   = g_api->GetFieldOffset("Human_Server", "m_lookLockOwner");
    g_offHumanServerMoveFlags       = g_api->GetFieldOffset("Human_Server", "m_moveFlags");
    g_offActionWpServerAction       = g_api->GetFieldOffset("ActionWP_Server", "m_action");
    g_offActionWpClientAction       = g_api->GetFieldOffset("ActionWP_Client", "m_action");
    g_offActionType                 = g_api->GetFieldOffset("sActionWP", "type");
    g_offActionOwnerId              = g_api->GetFieldOffset("sActionWP", "ownerId");
    g_offListPtrPtr                 = g_api->GetFieldOffset("List<ActionWP_Server *>", "m_list");
    g_offListPtrElements            = g_api->GetFieldOffset("List<ActionWP_Server *>", "m_elements");
    g_api->GetEnumValue("eActionType", "ACTION_LOOK_AT_DIR",        &g_actionLookAtDir);
    g_api->GetEnumValue("eActionType", "ACTION_LOOK_AT_DIR_LOCKED", &g_actionLookAtDirLocked);
    g_api->GetEnumValue("eActionType", "ACTION_LOOK_AT_POINT",      &g_actionLookAtPoint);
    g_api->GetEnumValue("Human_Server::eMoveFlags", "MOVEFLAG_LOCK_VIEW_DIR", &g_moveFlagLockViewDir);
    g_api->GetEnumValue("Human_Server::eMoveFlags", "MOVEFLAG_LOCK_AIM_DIR",  &g_moveFlagLockAimDir);

    int64_t fAutoResize = 0;
    g_api->GetEnumValue("ImGuiWindowFlags_", "ImGuiWindowFlags_AlwaysAutoResize", &fAutoResize);
    g_igWinFlags = (int32_t)fAutoResize;

    int64_t dtFloat = 8;
    if (g_api->GetEnumValue("ImGuiDataType_", "ImGuiDataType_Float", &dtFloat) == DK2ML_OK) {
        g_igDataTypeFloat = (int32_t)dtFloat;
    }

    if (pCtx && pBegin && pEnd && pText && pBtn && pSame && pSep && pChk) {
        g_ppImGuiCtx = (void**)pCtx;
        g_igBegin = (FnImGuiBegin)pBegin;
        g_igEnd = (FnImGuiEnd)pEnd;
        g_igText = (FnImGuiText)pText;
        g_igTextColored = (FnImGuiTextColored)pTextCol;
        g_igButton = (FnImGuiButton)pBtn;
        g_igSameLine = (FnImGuiSameLine)pSame;
        g_igSeparator = (FnImGuiSeparator)pSep;
        g_igCheckbox = (FnImGuiCheckbox)pChk;
        g_igSliderScalar = (FnImGuiSliderScalar)pSlider;
        g_imguiReady = true;
    } else {
        g_api->Log("WARN: ImGui symbols incomplete; in-mission panel disabled.");
    }

    /* Optional Keep Ready HUD indicator bindings (ImGui DrawList + Camera projection) */
    g_krHudAvailable = false;
    {
        void* pPushClip = g_api->ResolveSymbol("ImDrawList::PushClipRect");
        void* pPopClip  = g_api->ResolveSymbol("ImDrawList::PopClipRect");
        void* pPolyFill = g_api->ResolveSymbol("ImDrawList::AddConvexPolyFilled");
        void* pPolyline = g_api->ResolveSymbol("ImDrawList::AddPolyline");
        void* pGameGui  = g_api->ResolveSymbol("g_pGameGUI");
        void* pAnyMenu  = g_api->ResolveSymbol("GameGUI::IsAnyMenuOpened");

        int32_t offCam    = g_api->GetFieldOffset("GameClient", "m_camera");
        int32_t offView   = g_api->GetFieldOffset("Camera", "m_matView");
        int32_t offProj   = g_api->GetFieldOffset("Camera", "m_matProjection");
        int32_t offIo     = g_api->GetFieldOffset("ImGuiContext", "IO");
        int32_t offCurWin = g_api->GetFieldOffset("ImGuiContext", "CurrentWindow");
        int32_t offDisp   = g_api->GetFieldOffset("ImGuiIO", "DisplaySize");
        int32_t offWinDl  = g_api->GetFieldOffset("ImGuiWindow", "DrawList");
        g_offImGuiIOWantMouse = g_api->GetFieldOffset("ImGuiIO", "WantCaptureMouse");
        g_offImGuiIOWantKey   = g_api->GetFieldOffset("ImGuiIO", "WantCaptureKeyboard");
        if (offIo >= 0) g_offImGuiCtxIO = offIo;

        int64_t fNoDec = 0, fNoInp = 0, fNoBg = 0, fNoSave = 0, fNoFocus = 0, fNoFront = 0, fNoMove = 0;
        bool enumsOk =
            g_api->GetEnumValue("ImGuiWindowFlags_", "ImGuiWindowFlags_NoDecoration", &fNoDec) == DK2ML_OK &&
            g_api->GetEnumValue("ImGuiWindowFlags_", "ImGuiWindowFlags_NoInputs", &fNoInp) == DK2ML_OK &&
            g_api->GetEnumValue("ImGuiWindowFlags_", "ImGuiWindowFlags_NoBackground", &fNoBg) == DK2ML_OK &&
            g_api->GetEnumValue("ImGuiWindowFlags_", "ImGuiWindowFlags_NoSavedSettings", &fNoSave) == DK2ML_OK &&
            g_api->GetEnumValue("ImGuiWindowFlags_", "ImGuiWindowFlags_NoFocusOnAppearing", &fNoFocus) == DK2ML_OK &&
            g_api->GetEnumValue("ImGuiWindowFlags_", "ImGuiWindowFlags_NoBringToFrontOnFocus", &fNoFront) == DK2ML_OK &&
            g_api->GetEnumValue("ImGuiWindowFlags_", "ImGuiWindowFlags_NoMove", &fNoMove) == DK2ML_OK;

        int64_t fClosed = 1;
        g_api->GetEnumValue("ImDrawFlags_", "ImDrawFlags_Closed", &fClosed);

        if (pCtx && pBegin && pEnd && pPushClip && pPopClip && pPolyFill && pPolyline &&
            offCam >= 0 && offView >= 0 && offProj >= 0 && offIo >= 0 && offCurWin >= 0 && offDisp >= 0 && offWinDl >= 0 &&
            enumsOk) {
            g_ppImGuiCtx = (void**)pCtx;
            g_igBegin = (FnImGuiBegin)pBegin;
            g_igEnd = (FnImGuiEnd)pEnd;
            g_fnDrawPushClipRect = (FnDrawPushClipRect)pPushClip;
            g_fnDrawPopClipRect = (FnDrawPopClipRect)pPopClip;
            g_fnDrawAddConvexPolyFilled = (FnDrawAddConvexPolyFilled)pPolyFill;
            g_fnDrawAddPolyline = (FnDrawAddPolyline)pPolyline;
            g_ppGameGUI = (void**)pGameGui;
            g_fnIsAnyMenuOpened = (FnIsAnyMenuOpened)pAnyMenu;

            g_offGameClientCamera = offCam;
            g_offCameraMatView = offView;
            g_offCameraMatProj = offProj;
            g_offImGuiCtxIO = offIo;
            g_offImGuiCtxCurrentWin = offCurWin;
            g_offImGuiIODisplaySize = offDisp;
            g_offImGuiWinDrawList = offWinDl;
            g_imguiOverlayFlags = (int32_t)(fNoDec | fNoInp | fNoBg | fNoSave | fNoFocus | fNoFront | fNoMove);
            g_imguiDrawFlagsClosed = (int32_t)fClosed;
            g_krHudAvailable = true;
        }
    }

    return true;
}

static bool install_hook(void* target, DK2ML_PreFn pre, DK2ML_PostFn post, const char* label) {
    if (g_api->CreateSafeHook(target, pre, post, NULL) != DK2ML_OK ||
        g_api->EnableHook(target) != DK2ML_OK) {
        g_api->Log("ERROR: Failed to hook %s", label);
        return false;
    }
    return true;
}

/* --- Plugin entry point --- */

DK2ML_EXPORT int DK2ML_PluginInit(const DK2ML_API* api, const DK2ML_PluginInfo* info) {
    (void)info;
    if (!api || api->apiVersion < DK2ML_API_VERSION) return 1;
    g_api = api;

    if (api->GetConfigDir) {
        const wchar_t* dir = api->GetConfigDir();
        if (dir && dir[0] != L'\0') {
            swprintf(g_iniPath, sizeof(g_iniPath) / sizeof(g_iniPath[0]), L"%lssettings.ini", dir);
            load_settings();
        }
    }

    if (!resolve_all()) return 1;

    if (!install_hook(g_fnSetPrimaryAnim, hook_set_anim_pre, hook_set_anim_post, "Human_Client::SetPrimaryAnimation")) return 1;
    if (!install_hook(g_fnSetSecondaryAnim, hook_set_anim_pre, hook_set_anim_post, "Human_Client::SetSecondaryAnimation")) return 1;
    if (!install_hook(g_fnPlayAnimation, hook_anim_mgr_pre, NULL, "KHM::CAnimationManager::PlayAnimation")) return 1;
    if (!install_hook(g_fnGetAnimation, hook_anim_mgr_pre, NULL, "KHM::CAnimationManager::GetAnimation")) return 1;
    if (!install_hook(g_fnOnNewStateReceived, hook_on_new_state_pre, hook_on_new_state_post, "Human_Client::OnNewStateReceived")) return 1;
    if (g_coopSyncReady) {
        install_hook(g_fnNetProcessCommand, hook_net_process_command_pre, hook_net_process_command_post, "GameClient::Net_ProcessCommand");
    }
    if (g_attachFixReady) {
        install_hook(g_fnSetInventory, hook_set_inventory_pre, hook_set_inventory_post, "Human_Client::SetInventory");
    }
    if (g_topoFixReady) {
        install_hook(g_fnUpdateTransforms, hook_update_transforms_pre, hook_update_transforms_post, "KHM::CAnimationManager::UpdateTransforms");
    }

    api->Subscribe(DK2ML_EVENT_MAP_LOADED, on_map_loaded, NULL);
    api->Subscribe(DK2ML_EVENT_STATE_CHANGED, on_state_changed, NULL);
    api->Subscribe(DK2ML_EVENT_FRAME, on_frame, NULL);
    api->Subscribe(DK2ML_EVENT_GUI_LOADED, on_gui_loaded, NULL);

    if (api->structSize > offsetof(DK2ML_API, AddReplayData) && api->AddReplayData) {
        DK2ML_ReplayData rd;
        memset(&rd, 0, sizeof(rd));
        rd.structSize = sizeof(rd);
        rd.key = "local.ready_up";
        rd.save = on_replay_save;
        rd.load = on_replay_load;
        api->AddReplayData(&rd);
    }

    register_options();
    api->Log("Ready Up v%s initialized (imgui=%d, coop=%d, replay=%d, attachFix=%d/%d).",
             MOD_VERSION, g_imguiReady ? 1 : 0, g_coopSyncReady ? 1 : 0,
             (api->structSize > offsetof(DK2ML_API, AddReplayData) && api->AddReplayData) ? 1 : 0,
             g_attachFixReady ? 1 : 0, g_topoFixReady ? 1 : 0);
    return 0;
}
