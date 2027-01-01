/****************************************************************************
*                                                                           *
* Azimer's HLE Audio Plugin for Project64 Compatible N64 Emulators          *
* http://www.apollo64.com/                                                  *
* Copyright (C) 2000-2019 Azimer. All rights reserved.                      *
*                                                                           *
* License:                                                                  *
* GNU/GPLv2 http://www.gnu.org/licenses/gpl-2.0.html                        *
*                                                                           *
****************************************************************************/

#include "common.h"
#include "AudioSpec.h"

#include "SoundDriverInterface.h"
#include "SoundDriverFactory.h"

#include "audiohle.h"
#include "QueueExecutor.h"
//#include "rsp/rsp.h"

#if defined(_WIN32) || defined(DOWS)
#include <objbase.h>
#endif
#include <string.h> // memcpy(), strcpy()
#include <stdio.h> // needed for configuration

#ifdef USE_PRINTF
	#include <io.h>
	#include <fcntl.h>
	#include <ios>
	using namespace std;
#endif

SoundDriverInterface *snd = NULL;
QueueExecutor* executor = NULL;

bool ai_delayed_carry;  // Borrowed from MAME and Mupen64Plus
bool bBackendChanged = false;

void SetTimerResolution(void);

#ifdef USE_PRINTF
  void RedirectIOToConsole();
#endif

HINSTANCE hInstance;

#ifdef DOWS
#include <dlfcn.h>
#include <stdlib.h>

extern BOOL WINAPI DllMain( HINSTANCE hinst, DWORD reason, LPVOID reserved );

extern "C" void dows_dll_register(const char* name, void* dllMain, HMODULE hm);

__attribute__((visibility("hidden"))) IMAGE_DOS_HEADER __ImageBase;

__attribute__((constructor))
static void _enter()
{
    Dl_info info;
    if (!dladdr((void *)_enter, &info))
        abort();

    dows_dll_register(info.dli_fname, (void*) DllMain, (HMODULE) &__ImageBase);
}
#endif

#ifdef __GNUC__
extern "C"
#endif

#if defined(_WIN32) || defined(DOWS)
BOOL WINAPI DllMain(
  HINSTANCE hinstDLL,  // handle to DLL module
  DWORD fdwReason,     // reason for calling function
  LPVOID lpvReserved   // reserved
  ) {
	UNREFERENCED_PARAMETER(lpvReserved);
	UNREFERENCED_PARAMETER(fdwReason);
	hInstance = hinstDLL;
	return TRUE;
}
#endif

EXPORT void CALL DllAbout(HWND hParent) {
#if defined(_WIN32) || defined(_XBOX) || defined(DOWS)
	Configuration::AboutDialog(hParent);
#else
	puts(PLUGIN_VERSION);
#endif
}

EXPORT void CALL DllConfig(HWND hParent)
{
#if defined(_WIN32) && !defined(_XBOX) || defined(DOWS)
	SoundDriverType currentDriver = Configuration::getDriver();
	const std::string currentDevice = Configuration::getDevice();
	Configuration::ConfigDialog(hParent);
	if (executor != NULL && currentDevice != Configuration::getDevice())
	{
		executor->async([]() {
			if (snd != NULL)
				snd->OutputDeviceChanged();
		});
	}
	if (currentDriver != Configuration::getDriver())
	{
		bBackendChanged = true;
	}
#else
	fputs("To do:  Implement saving configuration settings.\n", stderr);
#endif
}

EXPORT void CALL DllTest(HWND hParent) {
#if defined(_WIN32) || defined(DOWS)
	MessageBoxA(hParent, "Nothing to test yet... ", "Test Box", MB_OK);
#else
	puts("DllTest");
#endif
}

// Initialization / Deinitalization Functions

// Note: We call CloseDLL just in case the audio plugin was already initialized...
AUDIO_INFO AudioInfo;
u32 Dacrate = 0;
static bool bStreamAudio = false;
static bool IsStreamAudioEnabled();

EXPORT Boolean CALL InitiateAudio(AUDIO_INFO Audio_Info) {
	if (!executor)
	{
		executor = new QueueExecutor;
		executor->start(true, []() {
#if defined(_WIN32) || defined(DOWS)
			CoInitializeEx(NULL, COINIT_MULTITHREADED);
#endif
		});
	}

	static std::once_flag Flag;
	std::call_once(Flag, []()
	{
		executor->sync([]()
		{
			SoundDriverFactory::Initialize();
		});
	});

	if (snd != NULL)
	{
		executor->async([]() {
			snd->AI_Shutdown();
			delete snd;
			snd = NULL;
		});
	}

#ifdef USE_PRINTF
	RedirectIOToConsole();
	DEBUG_OUTPUT("Logging to console enabled...\n");
#endif
	Dacrate = 0;
	//CloseDLL ();

#ifndef DOWS
	if (Configuration::getResTimer() == true)
	{
		SetTimerResolution();
	}
#endif

	memcpy(&AudioInfo, &Audio_Info, sizeof(AUDIO_INFO));
	DRAM = Audio_Info.RDRAM;
	DMEM = Audio_Info.DMEM;
	IMEM = Audio_Info.IMEM;

	Configuration::LoadDefaults();
	executor->sync([]() {
		snd = SoundDriverFactory::CreateSoundDriver(Configuration::getDriver());
	});

	if (snd == NULL)
		return FALSE;

	executor->sync([]() {
		snd->AI_Startup();
	});
	ai_delayed_carry = false;
	return TRUE;
}

EXPORT void CALL CloseDLL(void) {
	DEBUG_OUTPUT("Call: CloseDLL()\n");
	if (executor != NULL)
	{
		DWORD selfThread = GetCurrentThreadId();
		executor->stopAsync([=]() {
			if (snd != NULL)
			{
				snd->AI_Shutdown();
				delete snd;
				snd = NULL;
			}
			CoUninitialize();
			PostThreadMessage(selfThread, WM_APP + 1, 0, 0);
		});

		MSG msg;
		while (GetMessage(&msg, 0, 0, 0))
		{
			if (msg.message == WM_APP + 1)
				break;

			DispatchMessage(&msg);
		}

		executor->stopWait();
	}

	delete executor;
	executor = NULL;
}

EXPORT void CALL GetDllInfo(PLUGIN_INFO * PluginInfo) {
	PluginInfo->MemoryBswaped = TRUE;
	PluginInfo->NormalMemory  = FALSE;
	safe_strcpy(PluginInfo->Name, 100, PLUGIN_VERSION);
	PluginInfo->Type = PLUGIN_TYPE_AUDIO;
	PluginInfo->Version = 0x0101; // Set this to retain backwards compatibility
}

EXPORT void CALL ProcessAList(void) {
	if (snd == NULL)
		return;
	HLEStart ();
}

EXPORT void CALL RomOpen(void) 
{
	DEBUG_OUTPUT("Call: RomOpen()\n");
	bStreamAudio = IsStreamAudioEnabled();
	if (snd == NULL)
		return;
	//snd->AI_ResetAudio();
}

EXPORT void CALL RomClosed(void) 
{
	DEBUG_OUTPUT("Call: RomClosed()\n");
	Dacrate = 0; // Forces a revisit to initialize audio
	if (snd == NULL)
		return;

	executor->syncToThread([]() {
		if (bBackendChanged == true)
		{
			snd->AI_Shutdown();
			delete snd;
			snd = SoundDriverFactory::CreateSoundDriver(Configuration::getDriver());
			snd->AI_Startup();
			bBackendChanged = false;
		}
		else
		{
			snd->AI_ResetAudio();
		}
	});
}

EXPORT void CALL AiDacrateChanged(int SystemType) {
	u32 Frequency, video_clock;

	ai_delayed_carry = false;
	DEBUG_OUTPUT("Call: AiDacrateChanged()\n");
	if (snd == NULL)
		return;
	if (Dacrate == *AudioInfo.AI_DACRATE_REG)
		return;

	Dacrate = *AudioInfo.AI_DACRATE_REG & 0x00003FFF;
#ifdef _DEBUG
	if (Dacrate != *AudioInfo.AI_DACRATE_REG)
		MessageBoxA(
			NULL,
			"Unknown/reserved bits in AI_DACRATE_REG set.",
			"Warning",
			MB_ICONWARNING
		);
#endif
	switch (SystemType) {
		default         :  assert(FALSE);
		case SYSTEM_NTSC:  video_clock = 48681812; break;
		case SYSTEM_PAL :  video_clock = 49656530; break;
		case SYSTEM_MPAL:  video_clock = 48628316; break;
	}
	Frequency = video_clock / (Dacrate + 1);
	snd->AI_SetStreaming(bStreamAudio);
#if 1
	if (!snd->AI_NeedsStandardFrequency())
		{}
	else if ((Frequency > 7000) && (Frequency < 9000))
		Frequency = 8000;
	else if ((Frequency > 10000) && (Frequency < 12000))
		Frequency = 11025;
	else if ((Frequency > 18000) && (Frequency < 20000))
		Frequency = 19000;
	else if ((Frequency > 21000) && (Frequency < 23000))
		Frequency = 22050;
	else if ((Frequency > 31000) && (Frequency < 33000))
		Frequency = 32000;
	else if ((Frequency > 43000) && (Frequency < 45000))
		Frequency = 44100;
	else if ((Frequency > 47000) && (Frequency < 49000))
		Frequency = 48000;
	else
		DEBUG_OUTPUT("Unable to standardize Frequeny!\n");
#endif
	DEBUG_OUTPUT("Frequency = %i\n", Frequency);
	executor->syncToThread([=]() {
		snd->AI_SetFrequency(Frequency);
	});
}

EXPORT void CALL AiLenChanged(void) 
{
	u32 address = (*AudioInfo.AI_DRAM_ADDR_REG & 0x00FFFFF8);
	u32 length = (*AudioInfo.AI_LEN_REG & 0x3FFF8);

	if (snd == NULL)
		return;

	if (ai_delayed_carry)
		address += 0x2000;
	
	if (((address + length) & 0x1FFF) == 0)
		ai_delayed_carry = true;
	else
		ai_delayed_carry = false;

	snd->AI_LenChanged(AudioInfo.RDRAM + address, length);
}

extern "C" EXPORT void CALL LunaAiSamples(const u8 *samples, u32 length)
{
	if (snd != NULL)
		snd->AI_AddSamples(const_cast<u8 *>(samples), length);
}

EXPORT u32 CALL AiReadLength(void) {
	if (snd == NULL)
		return 0;
	*AudioInfo.AI_LEN_REG = snd->AI_ReadLength();
	return *AudioInfo.AI_LEN_REG;
}

EXPORT void CALL AiUpdate(Boolean Wait) {
	static int intCount = 0;

	if (snd == NULL)
	{
#if defined(_WIN32) || defined(_XBOX)
		Sleep(1);
#endif
		return;
	}
	snd->AI_Update(Wait);
}

char gPluginConfigDir[MAX_PATH]{};
namespace Zilmar
{
	short Set_PluginConfigDir = 0;
	short Set_StreamAudio = 0;
	enum SettingLocation
	{
		SettingType_ConstString = 0,
		SettingType_ConstValue = 1,
		SettingType_CfgFile = 2,
		SettingType_Registry = 3,
		SettingType_RelativePath = 4,
		TemporarySetting = 5,
		SettingType_RomDatabase = 6,
		SettingType_CheatSetting = 7,
		SettingType_GameSetting = 8,
		SettingType_BoolVariable = 9,
		SettingType_NumberVariable = 10,
		SettingType_StringVariable = 11,
		SettingType_SelectedDirectory = 12,
		SettingType_RdbSetting = 13,
	};

	enum SettingDataType
	{
		Data_DWORD = 0, Data_String = 1, Data_CPUTYPE = 2, Data_SelfMod = 3, Data_OnOff = 4, Data_YesNo = 5, Data_SaveChip = 6
	};

	typedef struct
	{
		uint32_t dwSize;
		int DefaultStartRange;
		int SettingStartRange;
		int MaximumSettings;
		int NoDefault;
		int DefaultLocation;
		void* handle;

		unsigned int(CALL* GetSetting)      (void* handle, int ID);
		const char* (CALL* GetSettingSz)    (void* handle, int ID, char* Buffer, int BufferLen);
		void(CALL* SetSetting)      (void* handle, int ID, unsigned int Value);
		void(CALL* SetSettingSz)    (void* handle, int ID, const char* Value);
		void(CALL* RegisterSetting) (void* handle, int ID, int DefaultID, SettingDataType Type,
			SettingLocation Location, const char* Category, const char* DefaultStr, uint32_t Value);
		void(CALL* UseUnregisteredSetting) (int ID);
	} PLUGIN_SETTINGS;

	typedef struct
	{
		unsigned int(CALL* FindSystemSettingId) (void* handle, const char* Name);
	} PLUGIN_SETTINGS2;

	static PLUGIN_SETTINGS  g_PluginSettings;
	static PLUGIN_SETTINGS2 g_PluginSettings2;
	static inline unsigned int GetSystemSetting(short SettingID)
	{
		return g_PluginSettings.GetSetting(g_PluginSettings.handle, SettingID);
	}

	static inline short FindSystemSettingId(const char* Name)
	{
		if (g_PluginSettings2.FindSystemSettingId && g_PluginSettings.handle)
		{
			return (short)g_PluginSettings2.FindSystemSettingId(g_PluginSettings.handle, Name);
		}
		return 0;
	}
}

static bool IsStreamAudioEnabled()
{
	return Zilmar::Set_StreamAudio != 0 && Zilmar::GetSystemSetting(Zilmar::Set_StreamAudio) != 0;
}

extern "C" EXPORT void CALL SetSettingInfo(Zilmar::PLUGIN_SETTINGS* info)
{
	Zilmar::g_PluginSettings = *info;
}

extern "C" EXPORT void CALL SetSettingInfo2(Zilmar::PLUGIN_SETTINGS2* info)
{
	Zilmar::g_PluginSettings2 = *info;
}

extern "C" EXPORT void CALL PluginLoaded(void)
{
	Zilmar::Set_StreamAudio = Zilmar::FindSystemSettingId("Stream Audio");
	int pluginConfigDir = Zilmar::FindSystemSettingId("Config Base Dir");
	if (pluginConfigDir)
	{
		const char* cfg = Zilmar::g_PluginSettings.GetSettingSz(Zilmar::g_PluginSettings.handle, pluginConfigDir, gPluginConfigDir, sizeof(gPluginConfigDir));
		if (!cfg)
			*gPluginConfigDir = '\0';
	}
}

int safe_strcpy(char* dst, size_t limit, const char* src)
{
#if defined(_MSC_VER) && !defined(_XBOX)
    return strcpy_s(dst, limit, src);
#else
    size_t bytes;
    int failure;

    if (dst == NULL || src == NULL)
        return (failure = 22); /* EINVAL, from MSVC <errno.h> */

    bytes = strlen(src) + 1; /* strlen("abc") + 1 == 4 bytes */
    failure = 34; /* ERANGE, from MSVC <errno.h> */
    if (bytes > limit)
        bytes = limit;
    else
        failure = 0;

    memcpy(dst, src, bytes);
    dst[limit - 1] = '\0'; /* in case of ERANGE, may not be null-terminated */
    return (failure);
#endif
}

#ifdef USE_PRINTF
static const WORD MAX_CONSOLE_LINES = 500;
void RedirectIOToConsole() {
#if !defined(_XBOX)
	//int hConHandle;
	//long lStdHandle;
	//CONSOLE_SCREEN_BUFFER_INFO coninfo;
	//FILE *fp;
	// allocate a console for this app
	FreeConsole();
	if (!AllocConsole())
		return;
	freopen_s((FILE**)stdout, "CONOUT$", "w", stdout);
	//// set the screen buffer to be big enough to let us scroll text
	//GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &coninfo);
	//coninfo.dwSize.Y = MAX_CONSOLE_LINES;
	//SetConsoleScreenBufferSize(GetStdHandle(STD_OUTPUT_HANDLE), coninfo.dwSize);
	//// redirect unbuffered STDOUT to the console
	//lStdHandle = (long)GetStdHandle(STD_OUTPUT_HANDLE);
	//hConHandle = _open_osfhandle(lStdHandle, _O_TEXT);
	//fp = _fdopen(hConHandle, "w");
	//*stdout = *fp;
	//setvbuf(stdout, NULL, _IONBF, 0);
	//// redirect unbuffered STDIN to the console
	//lStdHandle = (long)GetStdHandle(STD_INPUT_HANDLE);
	//hConHandle = _open_osfhandle(lStdHandle, _O_TEXT);
	//fp = _fdopen(hConHandle, "r");
	//*stdin = *fp;
	//setvbuf(stdin, NULL, _IONBF, 0);
	//// redirect unbuffered STDERR to the console
	//lStdHandle = (long)GetStdHandle(STD_ERROR_HANDLE);
	//hConHandle = _open_osfhandle(lStdHandle, _O_TEXT);
	//fp = _fdopen(hConHandle, "w");
	//*stderr = *fp;
	//setvbuf(stderr, NULL, _IONBF, 0);
	//// make cout, wcout, cin, wcin, wcerr, cerr, wclog and clog 
	//// point to console as well
	//ios::sync_with_stdio();
	
#endif
}

#endif

#ifdef _WIN32

typedef LONG(NTAPI* pSetTimerResolution)(ULONG RequestedResolution, BOOLEAN Set, PULONG ActualResolution);
typedef LONG(NTAPI* pQueryTimerResolution)(PULONG MinimumResolution, PULONG MaximumResolution, PULONG CurrentResolution);

/*
	Time resolution code borrowed from Project64-Audio
	Will be set as an optional parameter

 */
void SetTimerResolution(void)
{
	LONG status;
	pSetTimerResolution setFunction;
	pQueryTimerResolution queryFunction;
	ULONG minResolution, maxResolution, actualResolution;
	const HINSTANCE hLibrary = LoadLibrary("NTDLL.dll");
	if (hLibrary == NULL)
	{
		return;
	}

	queryFunction = (pQueryTimerResolution)GetProcAddress(hLibrary, "NtQueryTimerResolution");
	if (queryFunction == NULL)
	{
		return;
	}

	queryFunction(&minResolution, &maxResolution, &actualResolution);
	printf("Win32 Timer Resolution:\n\tMinimum Value:\t%u\n\tMaximum Value:\t%u\n\tActual Value:\t%u\n\n", minResolution, maxResolution, actualResolution);

	setFunction = (pSetTimerResolution)GetProcAddress(hLibrary, "NtSetTimerResolution");
	if (setFunction == NULL)
	{
		return;
	}

	status = setFunction(maxResolution, TRUE, &actualResolution);
}
#endif
