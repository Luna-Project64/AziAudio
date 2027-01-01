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
#include "Configuration.h"
#include "common.h"

#include <stdio.h>
#include "resource.h"
#include "SoundDriverInterface.h"
#include "SoundDriverFactory.h"
#include "QueueExecutor.h"
#ifdef ENABLE_BACKEND_XAUDIO2
#include "XAudio2SoundDriverModern.h"
#endif

#if defined(_WIN32) || defined(DOWS)
#include <windows.h>
extern HINSTANCE hInstance; // DLL's HINSTANCE
#endif

#include <string>

extern SoundDriverInterface *snd;
extern QueueExecutor *executor;

// ************* Member Variables *************

unsigned long Configuration::configVolume;
char Configuration::configAudioLogFolder[MAX_FOLDER_LENGTH];
std::string Configuration::configDevice;
std::mutex Configuration::configDeviceMutex;
Settings Configuration::currentSettings;
SoundDriverType Configuration::configDriver;

// Todo: Setting to identify which audio backend is being used

// ************* File-scope private Variables *************

// Todo: Remove -- these need to be reconsidered
//static int SelectedDSound;
// DirectSound selection
#ifdef _WIN32
static GUID EnumDeviceGUID[20];
static char EnumDeviceName[20][100];
static int EnumDeviceCount;
#endif

#if defined(_WIN32) || defined(DOWS)
static SoundDriverType EnumDriverType[10];
static int EnumDriverCount;
#endif

const char ConfigDir[] = "AziAudio";
const char ConfigName[] = "AziCfg.bin";
// const char *ConfigFile = "Config/AziCfg.bin";

extern char gPluginConfigDir[MAX_PATH];

#include <Shlobj.h>
#include <shlwapi.h>
static std::string ConfigFilePath()
{
	char szPath[MAX_PATH];
	if (*gPluginConfigDir)
	{
#ifndef DOWS
		strcpy_s(szPath, MAX_PATH, gPluginConfigDir);
#else
		strncpy(szPath, gPluginConfigDir, MAX_PATH);
#endif
	}
	else
	{
		SHGetFolderPath(NULL,
			CSIDL_APPDATA,
			NULL,
			0,
			szPath);
	}

	PathAppend(szPath, ConfigDir);
	CreateDirectory(szPath, nullptr);

	PathAppend(szPath, ConfigName);
	return szPath;
}

// Dialog Procedures
#if defined(_WIN32) || defined(DOWS)
//BOOL CALLBACK DSEnumProc(LPGUID lpGUID, LPCTSTR lpszDesc, LPCTSTR lpszDrvName, LPVOID lpContext);
INT_PTR CALLBACK ConfigProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
INT_PTR CALLBACK AdvancedProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
INT_PTR CALLBACK SettingsProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

static void ApplyVolume(u32 volume)
{
	if (executor == NULL)
		return;
	executor->async([volume]() {
		if (snd != NULL)
			snd->SetVolume(volume);
	});
}
#endif

void Configuration::LoadSettings()
{
	size_t file_size = 0;
	unsigned char azicfg[512];
	FILE *file;
	auto configFile = ConfigFilePath();
	file = fopen(configFile.c_str(), "rb");
	memset(azicfg, 0, sizeof(azicfg));
	if (file == NULL)
	{
		SaveSettings(); // Saves the config file with defaults
		return;
	}
	else
	{
		for (file_size = 0; file_size < sizeof(azicfg); file_size++) {
			const int character = fgetc(file);
			if (character < 0 || character > 255)
				break; /* hit EOF or a disk read error */
			azicfg[file_size] = (unsigned char)(character);
		}
		if (fclose(file) != 0)
			fputs("Failed to close config file stream.\n", stderr);
	}

	setSyncAudio((azicfg[0] != 0x00) ? true : false);
	setForceSync((azicfg[1] != 0x00) ? true : false);
	setAIEmulation((azicfg[2] != 0x00) ? true : false);
	setVolume((azicfg[3] > 100) ? 100 : azicfg[3]);
	if (file_size > 4)
	{
		setDriver((SoundDriverType)(azicfg[4] << 8 | azicfg[5]));
		if (configDriver < 0x1000 || configDriver > 0x1FFF)
			setDriver(SND_DRIVER_NOSOUND);
		if (azicfg[6] > 0) 	setBufferLevel(azicfg[6]);
		if (azicfg[7] > 0) 	setBufferFPS(azicfg[7]);
		if (azicfg[8] > 0) 	setBackendFPS(azicfg[8]);
		setDisallowSleepXA2((azicfg[9] != 0x00) ? true : false);
		setDisallowSleepDS8((azicfg[10] != 0x00) ? true : false);
		setDevice(std::string((const char *)&azicfg[12], azicfg[11]));
	}
	if (SoundDriverFactory::DriverExists(configDriver) == false)
	{
		configDriver = SoundDriverFactory::DefaultDriver();
	}
}
void Configuration::SaveSettings()
{
	auto configFile = ConfigFilePath();
	FILE *file;
	file = fopen(configFile.c_str(), "wb");
	if (file != NULL)
	{
		fprintf(file, "%c", getSyncAudio());
		fprintf(file, "%c", getForceSync());
		fprintf(file, "%c", getAIEmulation());
		fprintf(file, "%c", getVolume());
		fprintf(file, "%c%c", (getDriver() >> 8) & 0xFF, getDriver() & 0xFF);
		fprintf(file, "%c", getBufferLevel());
		fprintf(file, "%c", getBufferFPS());
		fprintf(file, "%c", getBackendFPS());
		fprintf(file, "%c", getDisallowSleepXA2());
		fprintf(file, "%c", getDisallowSleepDS8());
		const std::string device = getDevice();
		const size_t deviceLength = device.size() <= 255 ? device.size() : 0;
		fputc((int)deviceLength, file);
		fwrite(device.data(), 1, deviceLength, file);
		fclose(file);
	}
}

/*
	Loads the default values expected for Configuration.  This will also load the settings from a file if the configuration file exists
*/
void Configuration::LoadDefaults()
{
#ifdef _WIN32
	EnumDeviceCount = 0;
#endif
	EnumDriverCount = 0;
	safe_strcpy(Configuration::configAudioLogFolder, 499, "D:\\");
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS) && !defined(_XBOX)
	strcpy_s(Configuration::configAudioLogFolder, 500, "D:\\");
#else
	strcpy(Configuration::configAudioLogFolder, "D:\\");
#endif
#if 0 /* Disable Device Configuration */
	configDevice = NULL;
	if ((DirectSoundEnumerate(DSEnumProc, NULL)) != DS_OK)
	{
		EnumDeviceCount = 1;
		strcpy(EnumDeviceName[0], "Default");
		configDevice = NULL;
		printf("Unable to enumerate DirectSound devices\n");
	}
#endif
	setDevice("");
	configVolume = 0; /* 0:  max volume; 100:  min volume */
	EnumDriverCount = SoundDriverFactory::EnumDrivers(EnumDriverType, 10); // TODO: This needs to be fixed.  10 is an arbitrary number which doesn't meet the 20 set in MAX_FACTORY_DRIVERS
	setDriver(SoundDriverFactory::DefaultDriver());	
	setAIEmulation(true);
	setSyncAudio(false);
	setForceSync(false);
	setVolume(0);
	setFrequency(44100);
	setBitRate(16);
#ifdef DOWS
	// On my PC, 3 caused horrible crackling
	setBufferLevel(4);
#else
	setBufferLevel(3);
#endif
	setBufferFPS(45);
	setBackendFPS(90);
	setDisallowSleepDS8(false);
	setDisallowSleepXA2(false);
	setResTimer(true);
	LoadSettings();
}

#if defined(_WIN32) || defined(DOWS)
#pragma comment(lib, "comctl32.lib")
extern HINSTANCE hInstance;
void Configuration::ConfigDialog(HWND hParent)
{
	//DialogBox(hInstance, MAKEINTRESOURCE(IDD_CONFIG), hParent, ConfigProc);
	//return;
	PROPSHEETHEADER psh;
	PROPSHEETPAGE psp[2];
	
	memset(psp, 0, sizeof(psp));
	psp[0].dwSize = sizeof(PROPSHEETPAGE);
	psp[0].dwFlags = PSP_USETITLE;
	psp[0].hInstance = hInstance;
	psp[0].pszTemplate = MAKEINTRESOURCE(IDD_PROPPAGE_GENERAL);
	//psp[0].pszIcon = MAKEINTRESOURCE(IDI_FONT);
	psp[0].pfnDlgProc = SettingsProc;// FontDialogProc;
	psp[0].pszTitle = "Settings";// MAKEINTRESOURCE(IDS_FONT)
	psp[0].lParam = 0;
	psp[0].pfnCallback = NULL;

	psp[1].dwSize = sizeof(PROPSHEETPAGE);
	psp[1].dwFlags = PSP_USETITLE;
	psp[1].hInstance = hInstance;
	psp[1].pszTemplate = MAKEINTRESOURCE(IDD_PROPPAGE_ADVANCED);
	//psp[0].pszIcon = MAKEINTRESOURCE(IDI_FONT);
	psp[1].pfnDlgProc = AdvancedProc;// FontDialogProc;
	psp[1].pszTitle = "Advanced";// MAKEINTRESOURCE(IDS_FONT)
	psp[1].lParam = 0;
	psp[1].pfnCallback = NULL;

	memset(&psh, 0, sizeof(PROPSHEETHEADER));
	psh.dwSize = sizeof(PROPSHEETHEADER);
	psh.dwFlags = PSH_PROPSHEETPAGE;
	psh.hwndParent = hParent;
	psh.hInstance = hInstance;
	psh.pszCaption = "Audio Options";
	psh.nPages = sizeof(psp) / sizeof(PROPSHEETPAGE);
	psh.nStartPage = 0;
	psh.ppsp = (LPCPROPSHEETPAGE)&psp;
	psh.pfnCallback = NULL;

	PropertySheet(&psh);

	SaveSettings();
}

void Configuration::AboutDialog(HWND hParent)
{
#define ABOUTMESSAGE \
	PLUGIN_VERSION\
	"\nby Azimer\n"\
	"\nHome: https://www.apollo64.com/\n"\
	"Source: https://github.com/Azimer/AziAudio/\n"\
	"\n"\
	"MusyX code credited to Bobby Smiles and Mupen64Plus\n"

	MessageBoxA(hParent, ABOUTMESSAGE, "About", MB_OK|MB_ICONINFORMATION);
}
#endif

#if 0 /* Disable Device Enumeration */
// TODO: I think this can safely be removed
#ifdef _WIN32
BOOL CALLBACK DSEnumProc(LPGUID lpGUID, LPCTSTR lpszDesc, LPCTSTR lpszDrvName, LPVOID lpContext)
{
	UNREFERENCED_PARAMETER(lpszDrvName);
	UNREFERENCED_PARAMETER(lpContext);
	if (lpGUID == NULL)
	{
		safe_strcpy(EnumDeviceName[EnumDeviceCount], 99, "Default");
		memset(&EnumDeviceGUID[EnumDeviceCount], 0, sizeof(GUID));
	}
	else
	{
		safe_strcpy(EnumDeviceName[EnumDeviceCount], 99, lpszDesc);
		memcpy(&EnumDeviceGUID[EnumDeviceCount], lpGUID, sizeof(GUID));
	}
	EnumDeviceCount++;
	return TRUE;
}
#endif
#endif
#if defined(DOWS) || (defined(_WIN32) && !defined(_XBOX))
#if 0 // Unused code -- old configuration
INT_PTR CALLBACK Configuration::ConfigProc(
	HWND hDlg,  // handle to dialog box
	UINT uMsg,     // message
	WPARAM wParam, // first message parameter
	LPARAM lParam  // second message parameter
	) {
	UNREFERENCED_PARAMETER(lParam);
	int x; 
	switch (uMsg) {
	case WM_INITDIALOG:
		SendMessage(GetDlgItem(hDlg, IDC_DEVICE), CB_RESETCONTENT, 0, 0);
		
#if 0 /* Disable Device Enumeration */
		for (x = 0; x < EnumDeviceCount; x++) 
		{
			SendMessage(GetDlgItem(hDlg, IDC_DEVICE), CB_ADDSTRING, 0, (long)EnumDeviceName[x]);
			if (configDevice != NULL)
				if (memcmp(&EnumDeviceGUID, configDevice, sizeof(GUID)) == 0)
					SendMessage(GetDlgItem(hDlg, IDC_DEVICE), CB_SETCURSEL, x, 0);
		}
		if (configDevice == NULL)
			SendMessage(GetDlgItem(hDlg, IDC_DEVICE), CB_SETCURSEL, 0, 0);
#endif
		SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_RESETCONTENT, 0, 0);
		for (x = 0; x < EnumDriverCount; x++) 
		{
			SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_ADDSTRING, 0, (long)SoundDriverFactory::GetDriverDescription(EnumDriverType[x]));
			if (EnumDriverType[x] == configDriver)
				SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_SETCURSEL, x, 0);
		}

		SendMessage(GetDlgItem(hDlg, IDC_OLDSYNC), BM_SETCHECK, getForceSync() ? BST_CHECKED : BST_UNCHECKED, 0);
		SendMessage(GetDlgItem(hDlg, IDC_AUDIOSYNC), BM_SETCHECK, getSyncAudio() ? BST_CHECKED : BST_UNCHECKED, 0);
		SendMessage(GetDlgItem(hDlg, IDC_AI), BM_SETCHECK, getAIEmulation() ? BST_CHECKED : BST_UNCHECKED, 0);
		SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETPOS, TRUE, getVolume());
		SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETTICFREQ, 20, 0);
		SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETRANGEMIN, FALSE, 0);
		SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETRANGEMAX, FALSE, 100);
		if (Configuration::configVolume == 100)
		{
			SendMessage(GetDlgItem(hDlg, IDC_MUTE), BM_SETCHECK, BST_CHECKED, 0);
		}
		else
		{
			SendMessage(GetDlgItem(hDlg, IDC_MUTE), BM_SETCHECK, BST_UNCHECKED, 0);
		}
		break;
	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case IDOK:
			setForceSync(SendMessage(GetDlgItem(hDlg, IDC_OLDSYNC), BM_GETSTATE, 0, 0) == BST_CHECKED ? true : false);
			setSyncAudio(SendMessage(GetDlgItem(hDlg, IDC_AUDIOSYNC), BM_GETSTATE, 0, 0) == BST_CHECKED ? true : false);
			setAIEmulation(SendMessage(GetDlgItem(hDlg, IDC_AI), BM_GETSTATE, 0, 0) == BST_CHECKED ? true : false);
#if 0 /* Disable Device Enumeration - NYI */
			x = (int)SendMessage(GetDlgItem(hDlg, IDC_DEVICE), CB_GETCURSEL, 0, 0);  // TODO: need to save and switch devices
			if (x == 0)
				configDevice = NULL;
			else
				memcpy(&configDevice, &EnumDeviceGUID[x], sizeof(GUID));
#endif
			Configuration::configVolume = SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_GETPOS, 0, 0);
			ApplyVolume(Configuration::configVolume);

			x = (int)SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_GETCURSEL, 0, 0);
			if (EnumDriverType[x] != configDriver)
				configDriver = EnumDriverType[x];

			SaveSettings();

			EndDialog(hDlg, 0);
			break;
		case IDCANCEL:
			EndDialog(hDlg, 0);
			break;
		case IDC_MUTE:
			if (IsDlgButtonChecked(hDlg, IDC_MUTE))
			{
				SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETPOS, TRUE, 100);
				ApplyVolume(100);
			}
			else {
				SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETPOS, TRUE, configVolume);
				ApplyVolume(configVolume);
			}
			break;
		}
		break;
	case WM_KEYDOWN:
		break;
	case WM_VSCROLL:
		short int userReq = LOWORD(wParam);
		if (userReq == TB_ENDTRACK || userReq == TB_THUMBTRACK)
		{
			int dwPosition = SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_GETPOS, 0, 0);
			if (dwPosition == 100)
			{
				SendMessage(GetDlgItem(hDlg, IDC_MUTE), BM_SETCHECK, BST_CHECKED, 0);
			}
			else
			{
				SendMessage(GetDlgItem(hDlg, IDC_MUTE), BM_SETCHECK, BST_UNCHECKED, 0);
			}
			configVolume = dwPosition;
			ApplyVolume(dwPosition);
		}
		break;
	}

	return FALSE;

}
#endif

void Configuration::ResetAdvancedPage(HWND hDlg)
{
	Settings tmp = currentSettings;
	SendMessage(GetDlgItem(hDlg, IDC_OLDSYNC), BM_SETCHECK, tmp.configForceSync ? BST_CHECKED : BST_UNCHECKED, 0);
	SendMessage(GetDlgItem(hDlg, IDC_AUDIOSYNC), BM_SETCHECK, tmp.configSyncAudio ? BST_CHECKED : BST_UNCHECKED, 0);
	SendMessage(GetDlgItem(hDlg, IDC_AI), BM_SETCHECK, tmp.configAIEmulation ? BST_CHECKED : BST_UNCHECKED, 0);
	SendMessage(GetDlgItem(hDlg, IDC_BUFFERS), TBM_SETTICFREQ, 1, 0);
	SendMessage(GetDlgItem(hDlg, IDC_BUFFERS), TBM_SETRANGEMIN, FALSE, 2);
	SendMessage(GetDlgItem(hDlg, IDC_BUFFERS), TBM_SETRANGEMAX, FALSE, 15);
	SendMessage(GetDlgItem(hDlg, IDC_BUFFERS), TBM_SETPOS, TRUE, tmp.configBufferLevel);
	SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BACKFPS), TBM_SETTICFREQ, 1, 0);
	SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BACKFPS), TBM_SETRANGEMIN, FALSE, 1);
	SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BACKFPS), TBM_SETRANGEMAX, FALSE, 8);
	SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BACKFPS), TBM_SETPOS, TRUE, (tmp.configBackendFPS / 15));
	SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BUFFERFPS), TBM_SETTICFREQ, 1, 0);
	SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BUFFERFPS), TBM_SETRANGEMIN, FALSE, 1);
	SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BUFFERFPS), TBM_SETRANGEMAX, FALSE, 8);
	SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BUFFERFPS), TBM_SETPOS, TRUE, (tmp.configBufferFPS / 15));
	SendMessage(GetDlgItem(hDlg, IDC_DISALLOWDS8), BM_SETCHECK, tmp.configDisallowSleepDS8 ? BST_CHECKED : BST_UNCHECKED, 0);
	SendMessage(GetDlgItem(hDlg, IDC_DISALLOWXA2), BM_SETCHECK, tmp.configDisallowSleepXA2 ? BST_CHECKED : BST_UNCHECKED, 0);
	char textPos[20];
	sprintf(textPos, "%i", tmp.configBufferLevel);
	SetDlgItemText(hDlg, IDC_BUFFERS_TEXT, (LPCSTR)textPos);
	sprintf(textPos, "%i ms", 1000 / tmp.configBackendFPS);
	SetDlgItemText(hDlg, IDC_SLIDER_BACKFPS_TEXT, (LPCSTR)textPos);
	sprintf(textPos, "%i ms", 1000 / tmp.configBufferFPS);
	SetDlgItemText(hDlg, IDC_SLIDER_BUFFERFPS_TEXT, (LPCSTR)textPos);
}

INT_PTR CALLBACK Configuration::AdvancedProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	UNREFERENCED_PARAMETER(wParam);

	switch (uMsg)
	{
	case WM_INITDIALOG:
		{
			SendMessage(GetDlgItem(hDlg, IDC_PROFILE), CB_RESETCONTENT, 0, 0);
			ResetAdvancedPage(hDlg);
	}
		break;
	//case WM_COMMAND:
	//{
	//	switch (LOWORD(wParam))
	//	{
	//	}
	//}
	break;
	case WM_NOTIFY:
		if (((NMHDR FAR *) lParam)->code == PSN_APPLY) {
			setForceSync(SendMessage(GetDlgItem(hDlg, IDC_OLDSYNC), BM_GETSTATE, 0, 0) == BST_CHECKED ? true : false);
			setSyncAudio(SendMessage(GetDlgItem(hDlg, IDC_AUDIOSYNC), BM_GETSTATE, 0, 0) == BST_CHECKED ? true : false);
			setAIEmulation(SendMessage(GetDlgItem(hDlg, IDC_AI), BM_GETSTATE, 0, 0) == BST_CHECKED ? true : false);
			setBufferLevel((unsigned long)SendMessage(GetDlgItem(hDlg, IDC_BUFFERS), TBM_GETPOS, 0, 0));
			setBackendFPS((unsigned long)SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BACKFPS), TBM_GETPOS, 0, 0) * 15);
			setBufferFPS((unsigned long)SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BUFFERFPS), TBM_GETPOS, 0, 0) * 15);
			setDisallowSleepDS8(SendMessage(GetDlgItem(hDlg, IDC_DISALLOWDS8), BM_GETSTATE, 0, 0) == BST_CHECKED ? true : false);
			setDisallowSleepXA2(SendMessage(GetDlgItem(hDlg, IDC_DISALLOWXA2), BM_GETSTATE, 0, 0) == BST_CHECKED ? true : false);
		}
		else if (((NMHDR FAR *) lParam)->code == PSN_RESET) {
		}
		break;
	case WM_HSCROLL:
		if (lParam != NULL)
		{
			char textPos[20];
			unsigned long dwPosition;
			switch (GetDlgCtrlID((HWND)lParam))
			{
				case IDC_BUFFERS:					
					dwPosition = (unsigned long)SendMessage(GetDlgItem(hDlg, IDC_BUFFERS), TBM_GETPOS, 0, 0);
					sprintf(textPos, "%i", dwPosition);
					SetDlgItemText(hDlg, IDC_BUFFERS_TEXT, (LPCSTR)textPos);
					break;
				case IDC_SLIDER_BACKFPS:
					dwPosition = (unsigned long)SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BACKFPS), TBM_GETPOS, 0, 0);
					sprintf(textPos, "%i ms", (DWORD)(1000/(dwPosition*15)));
					SetDlgItemText(hDlg, IDC_SLIDER_BACKFPS_TEXT, (LPCSTR)textPos);
					break;
				case IDC_SLIDER_BUFFERFPS:
					dwPosition = (unsigned long)SendMessage(GetDlgItem(hDlg, IDC_SLIDER_BUFFERFPS), TBM_GETPOS, 0, 0);
					sprintf(textPos, "%i ms", (DWORD)(1000 / (dwPosition * 15)));
					SetDlgItemText(hDlg, IDC_SLIDER_BUFFERFPS_TEXT, (LPCSTR)textPos);
					break;
			}
		}
	default:
		return FALSE;
	}
	return TRUE;
}

#ifdef ENABLE_BACKEND_XAUDIO2
static std::vector<OutputDevice> dialogDevices;
#endif

static SoundDriverType SelectedDriver(HWND hDlg)
{
	const int index = (int)SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_GETCURSEL, 0, 0);
	return index >= 0 && index < EnumDriverCount ? EnumDriverType[index] : SND_DRIVER_NOSOUND;
}

static void FillDeviceList(HWND hDlg, const std::string &selected)
{
	HWND combo = GetDlgItem(hDlg, IDC_DEVICE);
	SendMessage(combo, CB_RESETCONTENT, 0, 0);
	SendMessage(combo, CB_ADDSTRING, 0, (LPARAM)"Default");
	SendMessage(combo, CB_SETCURSEL, 0, 0);

	bool supported = false;
#ifdef ENABLE_BACKEND_XAUDIO2
	supported = SelectedDriver(hDlg) == SND_DRIVER_XA2_MODERN;
	dialogDevices.clear();
	if (supported)
	{
		dialogDevices = XAudio2SoundDriverModern::EnumDevices();
		bool found = selected.empty();
		for (const auto &device : dialogDevices)
			found = found || device.id == selected;
		if (!found)
			dialogDevices.push_back({ selected, "Saved device (not connected)" });

		for (size_t i = 0; i < dialogDevices.size(); i++)
		{
			WCHAR name[512];
			if (!MultiByteToWideChar(CP_UTF8, 0, dialogDevices[i].name.c_str(), -1, name, 512))
				name[0] = 0;
			SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)name);
			if (dialogDevices[i].id == selected)
				SendMessage(combo, CB_SETCURSEL, i + 1, 0);
		}
	}
#endif
	EnableWindow(combo, supported);
}

INT_PTR CALLBACK Configuration::SettingsProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	int x;
	switch (uMsg)
	{
	case WM_INITDIALOG:
		SendMessage(GetDlgItem(hDlg, IDC_DEVICE), CB_RESETCONTENT, 0, 0);
		SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_RESETCONTENT, 0, 0);
		for (x = 0; x < EnumDriverCount; x++)
		{
			SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_ADDSTRING, 0, (LPARAM)SoundDriverFactory::GetDriverDescription(EnumDriverType[x]));
			if (EnumDriverType[x] == configDriver)
				SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_SETCURSEL, x, 0);
		}
		FillDeviceList(hDlg, getDevice());
		SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETPOS, TRUE, Configuration::configVolume);
		SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETTICFREQ, 20, 0);
		SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETRANGEMIN, FALSE, 0);
		SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETRANGEMAX, FALSE, 100);
		if (Configuration::configVolume == 100)
		{
			SendMessage(GetDlgItem(hDlg, IDC_MUTE), BM_SETCHECK, BST_CHECKED, 0);
		}
		else
		{
			SendMessage(GetDlgItem(hDlg, IDC_MUTE), BM_SETCHECK, BST_UNCHECKED, 0);
		}
		break;
	case WM_NOTIFY:
		if (((NMHDR FAR *) lParam)->code == PSN_APPLY) {
			Configuration::configVolume = (unsigned long)SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_GETPOS, 0, 0);
			ApplyVolume(Configuration::configVolume);

			x = (unsigned long)SendMessage(GetDlgItem(hDlg, IDC_BACKEND), CB_GETCURSEL, 0, 0);
			if (EnumDriverType[x] != configDriver)
				configDriver = EnumDriverType[x];

#ifdef ENABLE_BACKEND_XAUDIO2
			if (SelectedDriver(hDlg) == SND_DRIVER_XA2_MODERN)
			{
				x = (int)SendMessage(GetDlgItem(hDlg, IDC_DEVICE), CB_GETCURSEL, 0, 0);
				setDevice(x > 0 && x <= (int)dialogDevices.size() ? dialogDevices[x - 1].id : "");
			}
#endif
		}
		break;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
			case IDC_BACKEND:
				if (HIWORD(wParam) == CBN_SELCHANGE)
					FillDeviceList(hDlg, getDevice());
				break;
			case IDC_MUTE:
			{
				if (IsDlgButtonChecked(hDlg, IDC_MUTE))
				{
					SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETPOS, TRUE, 100);
					ApplyVolume(100);
				}
				else 
				{
					SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_SETPOS, TRUE, configVolume);
					ApplyVolume(configVolume);
				}
			}
		}
		break;
	case WM_VSCROLL:
	{
		short int userReq = LOWORD(wParam);
		if (userReq == TB_ENDTRACK || userReq == TB_THUMBTRACK)
		{
			unsigned long dwPosition = (unsigned long)SendMessage(GetDlgItem(hDlg, IDC_VOLUME), TBM_GETPOS, 0, 0);
			if (dwPosition == 100)
			{
				SendMessage(GetDlgItem(hDlg, IDC_MUTE), BM_SETCHECK, BST_CHECKED, 0);
			}
			else
			{
				SendMessage(GetDlgItem(hDlg, IDC_MUTE), BM_SETCHECK, BST_UNCHECKED, 0);
			}
			configVolume = dwPosition;
			ApplyVolume(dwPosition);
		}
		break;
	}
	default:
		return FALSE;
	}
	return TRUE;
}



#endif
