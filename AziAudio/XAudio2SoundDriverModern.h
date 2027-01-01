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

#pragma once
#ifdef _WIN32
#include <Windows.h>
#endif

#include "SoundDriver.h"
#include <xaudio2.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

class DeviceWatcher;
class XAudio2SoundDriverModern;

struct OutputDevice
{
	std::string id;
	std::string name;
};

class VoiceCallbackModern : public IXAudio2VoiceCallback
{
public:
	//HANDLE hBufferEndEvent;
	VoiceCallbackModern() /*: hBufferEndEvent(CreateEvent(NULL, FALSE, FALSE, NULL))*/{}
	~VoiceCallbackModern(){/* CloseHandle(hBufferEndEvent); */}

	//Called when the voice has just finished playing a contiguous audio stream.
	void __stdcall OnStreamEnd() {/* SetEvent(hBufferEndEvent); */}

	//Unused methods are stubs
	
	void __stdcall OnVoiceProcessingPassEnd() { }
	void __stdcall OnVoiceProcessingPassStart(UINT32 SamplesRequired);// {}
	void __stdcall OnBufferEnd(void * pBufferContext);//    {}
	void __stdcall OnBufferStart(void * pBufferContext) { UNREFERENCED_PARAMETER(pBufferContext); }
	void __stdcall OnLoopEnd(void * pBufferContext) { UNREFERENCED_PARAMETER(pBufferContext); }
	void __stdcall OnVoiceError(void * pBufferContext, HRESULT Error) { UNREFERENCED_PARAMETER(pBufferContext); UNREFERENCED_PARAMETER(Error); }
	
	/*
	STDMETHOD_(void, OnVoiceProcessingPassStart) (THIS_ UINT32 BytesRequired);
	STDMETHOD_(void, OnVoiceProcessingPassEnd) (THIS);
	STDMETHOD_(void, OnStreamEnd) (THIS);
	STDMETHOD_(void, OnBufferStart) (THIS_ void* pBufferContext);
	STDMETHOD_(void, OnBufferEnd) (THIS_ void* pBufferContext);
	STDMETHOD_(void, OnLoopEnd) (THIS_ void* pBufferContext);
	STDMETHOD_(void, OnVoiceError) (THIS_ void* pBufferContext, HRESULT Error);
	*/
};

class EngineCallbackModern : public IXAudio2EngineCallback
{
public:
	void __stdcall OnProcessingPassStart() {}
	void __stdcall OnProcessingPassEnd() {}
	void __stdcall OnCriticalError(HRESULT Error);

	XAudio2SoundDriverModern *driver = NULL;
};

class XAudio2SoundDriverModern :
	public SoundDriver
{	
public:
	XAudio2SoundDriverModern();
	~XAudio2SoundDriverModern();
	
	// Setup and Teardown Functions
	BOOL Initialize();
	void DeInitialize();

	BOOL Setup(const std::string &device); // Empty for the default device
	void Teardown();

	// Buffer Functions for the Audio Code
	void SetFrequency(u32 Frequency);           // Sets the Nintendo64 Game Audio Frequency
	void PlayBuffer(IXAudio2SourceVoice *voice, u8* data, int bufferSize);
	bool AI_NeedsStandardFrequency() { return !m_isStreaming.load(std::memory_order_relaxed); }

	// Management functions
	void AiUpdate(BOOL Wait);
	void StopAudio();							// Stops the Audio PlayBack (as if paused)
	void StartAudio();							// Starts the Audio PlayBack (as if unpaused)
	void StopAudioThread();
	void StartAudioThread(std::chrono::steady_clock::time_point retryAt);

	void SetVolume(u32 volume);
	void OutputDeviceChanged();
	void OnDeviceAvailable();
	void OnEngineLost();

	static std::vector<OutputDevice> EnumDevices();

	static SoundDriverInterface* CreateSoundDriver() { return new XAudio2SoundDriverModern(); }
	static bool ValidateDriver();

protected:

	bool dllInitialized;
	static DWORD WINAPI AudioThreadProc(LPVOID lpParameter);
	void OnSamplesAdded();

private:
	void Reconcile();
	void QueueReconcile(bool deviceChanged);

	std::unique_ptr<DeviceWatcher> m_watcher; // Only while there is no output
	std::string m_openDevice;
	std::atomic<bool> m_engineLost{false};
	u32    m_requestedFrequency = 0; // 0 when there is nothing to play
	int    m_openAttempts = 0;
	u32    iCurFrequency = 0;
	HANDLE hAudioThread;
	std::atomic<bool> bStopAudioThread;
};

/*
 * The GNU C++ compiler (ported to Windows through MinGW, for example)
 * references system C++ headers that use `__in` and `__out` for things
 * related to C++, which conflicts with Microsoft's <sal.h> driver macros for
 * the XAudio2 API.  Perhaps either side could be blamed for this, but I
 * think that it shouldn't hurt to un-define the __in and __out stuff after
 * we have finished prototyping everything relevant to XAudio2.  -- cxd4
 */
#if !defined(_MSC_VER)
#undef __in
#undef __out
#endif
