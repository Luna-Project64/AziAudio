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
#if defined(ENABLE_BACKEND_XAUDIO2)
#include "XAudio2SoundDriverModern.h"
#include "AudioSpec.h"
#include <stdio.h>
#include <atomic>
#include <chrono>
#include "SoundDriverRegistrar.h"

REGISTER_DRIVER(XAudio2SoundDriverModern, SND_DRIVER_XA2_MODERN, "XAudio2 Driver Modern", 16)

static IXAudio2* g_engine;
static IXAudio2SourceVoice* g_source;
static IXAudio2MasteringVoice* g_master;

static bool audioIsPlaying = false;
static bool canPlay = false;

static const int RING_SIZE = 16;
static u8 bufferData[RING_SIZE][44100 * 4];
static int writeBuffer = 0;
static int readBuffer = 0;
static int filledBuffers;
static int bufferBytes;
static int lastLength = 1;

static int cacheSize = 0;
static int interrupts = 0;
static VoiceCallbackModern voiceCallback;

static std::atomic<int> QUEUE_TARGET{3};
static std::atomic<int> g_queued;
static std::atomic<uint32_t> g_wakeGen;

static void WakeAudioThread()
{
	g_wakeGen.fetch_add(1, std::memory_order_release);
	g_wakeGen.notify_all();
}

bool XAudio2SoundDriverModern::ValidateDriver()
{
#ifndef DOWS
	auto hndl = LoadLibraryEx(XAUDIO2_DLL, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (hndl)
	{
		FreeLibrary(hndl);
	}

	return !!hndl;
#else
	return true;
#endif
}

XAudio2SoundDriverModern::XAudio2SoundDriverModern()
{
	g_engine = NULL;
	g_source = NULL;
	g_master = NULL;
	dllInitialized = false;
	bStopAudioThread = false;
	hAudioThread = NULL;
}


XAudio2SoundDriverModern::~XAudio2SoundDriverModern()
{
	DeInitialize();
	//Teardown();
}
static HANDLE hMutex;


BOOL XAudio2SoundDriverModern::Initialize()
{
	if (g_source != NULL)
	{
		g_source->Start();
	}
	audioIsPlaying = false;
	writeBuffer = 0;
	readBuffer = 0;
	filledBuffers = 0;
	bufferBytes = 0;
	lastLength = 1;

	cacheSize = 0;
	interrupts = 0;
	return false;
}

void xaudioUpdateBufferLevels(unsigned long buffersCount)
{
	if (buffersCount > 15)
		buffersCount = 15;
	if (buffersCount < 2)
		buffersCount = 2;

	QUEUE_TARGET.store(buffersCount, std::memory_order_relaxed);
}

BOOL XAudio2SoundDriverModern::Setup()
{
	if (dllInitialized == true) return true;
	dllInitialized = true;
	hAudioThread = NULL;
	audioIsPlaying = false;
	writeBuffer = 0;
	readBuffer = 0;
	filledBuffers = 0;
	bufferBytes = 0;
	lastLength = 1;

	cacheSize = 0;
	interrupts = 0;

	hMutex = CreateMutex(NULL, FALSE, NULL);
#ifdef DOWS
	if (FAILED(XAudio2Create(&g_engine, 0, XAUDIO2_DEFAULT_PROCESSOR)))
#else
	if (FAILED(XAudio2Create(&g_engine)))
#endif
	{
		return -1;
	}

	if (FAILED(g_engine->CreateMasteringVoice(&g_master)))
	{
		g_engine->Release();
		return -2;
	}
	canPlay = true;

	// Load Wave File

	WAVEFORMATEX wfm;

	memset(&wfm, 0, sizeof(WAVEFORMATEX));

	wfm.wFormatTag = WAVE_FORMAT_PCM;
	wfm.nChannels = 2;
	wfm.nSamplesPerSec = 44100;
	wfm.wBitsPerSample = 16; // TODO: Allow 8bit audio...
	wfm.nBlockAlign = wfm.wBitsPerSample / 8 * wfm.nChannels;
	wfm.nAvgBytesPerSec = wfm.nSamplesPerSec * wfm.nBlockAlign;


	if (FAILED(g_engine->CreateSourceVoice(&g_source, &wfm, 0, XAUDIO2_DEFAULT_FREQ_RATIO, &voiceCallback, NULL, NULL)))
	{
		g_engine->Release();
		return -3;
	}

	g_queued.store(0, std::memory_order_relaxed);
	xaudioUpdateBufferLevels(Configuration::getBufferLevel());
	g_source->Start();
	SetVolume(Configuration::getVolume());

	return FALSE;
}
void XAudio2SoundDriverModern::DeInitialize()
{
	Teardown();
}

void XAudio2SoundDriverModern::Teardown()
{
	if (dllInitialized == false) return;
	canPlay = false;
	StopAudioThread();
	if (hMutex != NULL)
		WaitForSingleObject(hMutex, INFINITE);
	if (g_source != NULL)
	{
		g_source->Stop();
		g_source->FlushSourceBuffers();
		if (hMutex != NULL) ReleaseMutex(hMutex);
		g_source->DestroyVoice();
	}
	if (g_master != NULL) g_master->DestroyVoice();
	if (g_engine != NULL)
	{
		g_engine->StopEngine();
		g_engine->Release();
	}
	g_engine = NULL;
	g_master = NULL;
	g_source = NULL;
	if (hMutex != NULL)
	{
		ReleaseMutex(hMutex);
		CloseHandle(hMutex);
	}
	hMutex = NULL;
	dllInitialized = false;
	canPlay = false;
}

void XAudio2SoundDriverModern::PlayBuffer(u8* data, int bufferSize)
{
	XAUDIO2_BUFFER xa2buff;

	xa2buff.Flags = XAUDIO2_END_OF_STREAM; // Suppress XAudio2 warnings
	xa2buff.PlayBegin = 0;
	xa2buff.PlayLength = 0;
	xa2buff.LoopBegin = 0;
	xa2buff.LoopLength = 0;
	xa2buff.LoopCount = 0;
	xa2buff.pContext = NULL;
	xa2buff.AudioBytes = bufferSize;
	xa2buff.pAudioData = data;
	if (canPlay)
	{
		g_queued.fetch_add(1, std::memory_order_relaxed);
		if (FAILED(g_source->SubmitSourceBuffer(&xa2buff)))
			g_queued.fetch_sub(1, std::memory_order_relaxed);
	}

	XAUDIO2_VOICE_STATE xvs;
	g_source->GetState(&xvs);

	assert(xvs.BuffersQueued <= (UINT32)QUEUE_TARGET.load(std::memory_order_relaxed));

}

void XAudio2SoundDriverModern::SetFrequency(u32 Frequency)
{
	if (Frequency < 1000)
		return;

	if (hAudioThread != NULL)
	{
		if (Frequency == iCurFrequency)
			return;

		StopAudioThread();
		Teardown();
		Setup();
	}

	if (Setup() < 0) /* failed to apply a sound device */
		return;

	cacheSize = (u32)((Frequency / Configuration::getBackendFPS())) * 4;
	g_source->FlushSourceBuffers();
	g_source->SetSourceSampleRate(Frequency);

	StartAudioThread();
	iCurFrequency = Frequency;
}

void XAudio2SoundDriverModern::OnSamplesAdded()
{
	if (m_isStreaming.load(std::memory_order_relaxed) && g_queued.load(std::memory_order_relaxed) < QUEUE_TARGET.load(std::memory_order_relaxed) && HasSamples(cacheSize))
		WakeAudioThread();
}

void XAudio2SoundDriverModern::AiUpdate(BOOL Wait)
{
	if (Wait)
		WaitMessage();
}

DWORD WINAPI XAudio2SoundDriverModern::AudioThreadProc(LPVOID lpParameter)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	XAudio2SoundDriverModern* driver = (XAudio2SoundDriverModern*)lpParameter;
	static int idx = 0;  // TODO: This needs to be moved...

	for (;;)
	{
		uint32_t gen = g_wakeGen.load(std::memory_order_acquire);
		if (driver->bStopAudioThread)
			break;

		if (g_source == NULL)
		{
			g_wakeGen.wait(gen);
			continue;
		}

		if (g_queued.load(std::memory_order_relaxed) >= QUEUE_TARGET.load(std::memory_order_relaxed))
		{
			g_wakeGen.wait(gen);
			continue;
		}

		if (driver->m_isStreaming.load(std::memory_order_relaxed) && g_queued.load(std::memory_order_relaxed) > 1 && !driver->HasSamples(cacheSize))
		{
			g_wakeGen.wait(gen);
			continue;
		}

		u32 len = driver->LoadAiBuffer(bufferData[idx], cacheSize);
		if (len > 0)
		{
			driver->PlayBuffer(bufferData[idx], len);
			idx = (idx + 1) % RING_SIZE;
		}
	}
	return 0;
}

void XAudio2SoundDriverModern::StartAudioThread()
{
	if (hAudioThread == NULL && dllInitialized == true)
	{
		DEBUG_OUTPUT("Audio Thread created\n");
		bStopAudioThread = false;
		hAudioThread = CreateThread(NULL, 0, AudioThreadProc, this, 0, NULL);
		assert(hAudioThread != NULL);
	}
}

void XAudio2SoundDriverModern::StopAudioThread()
{
	if (hAudioThread != NULL)
	{
		bStopAudioThread = true;
		WakeAudioThread();
		DWORD result = WaitForSingleObject(hAudioThread, 5000);
		if (result != WAIT_OBJECT_0)
		{
			TerminateThread(hAudioThread, 0);
		}
		DEBUG_OUTPUT("Audio Thread terminated\n");
	}
	hAudioThread = NULL;
	iCurFrequency = 0;
	bStopAudioThread = false;
}

void XAudio2SoundDriverModern::StopAudio()
{
	
	audioIsPlaying = false;
	StopAudioThread();
	if (g_source != NULL)
	{
		g_source->Stop();
		g_source->FlushSourceBuffers();
	}
		
}

void XAudio2SoundDriverModern::StartAudio()
{
	audioIsPlaying = true;
	StartAudioThread();
}

// 100 - Mute to 0 - Full Volume
void XAudio2SoundDriverModern::SetVolume(u32 volume)
{
	float xaVolume = 1.0f - ((float)volume / 100.0f);
	if (g_source != NULL) g_source->SetVolume(xaVolume);
	//XAUDIO2_MAX_VOLUME_LEVEL
}


void __stdcall VoiceCallbackModern::OnBufferEnd(void * pBufferContext)
{
	UNREFERENCED_PARAMETER(pBufferContext);
	int remaining = g_queued.fetch_sub(1, std::memory_order_relaxed) - 1;
	if (remaining < QUEUE_TARGET.load(std::memory_order_relaxed))
		WakeAudioThread();
}

void __stdcall VoiceCallbackModern::OnVoiceProcessingPassStart(UINT32 SamplesRequired)
{
	UNREFERENCED_PARAMETER(SamplesRequired);
}

#endif
