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
#include <thread>
#include "SoundDriverRegistrar.h"
#include "QueueExecutor.h"
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>

extern SoundDriverInterface *snd;
extern QueueExecutor* executor;

REGISTER_DRIVER(XAudio2SoundDriverModern, SND_DRIVER_XA2_MODERN, "XAudio2 Driver Modern", 16)

static IXAudio2* g_engine;
static IXAudio2SourceVoice* g_source;
static IXAudio2MasteringVoice* g_master;

static bool audioIsPlaying = false;

static const int RING_SIZE = 16;
static u8 bufferData[RING_SIZE][44100 * 4];
static int writeBuffer = 0;
static int readBuffer = 0;
static int filledBuffers;
static int bufferBytes;
static int lastLength = 1;

static std::atomic<int> cacheSize{0};
static int interrupts = 0;
static VoiceCallbackModern voiceCallback;
static EngineCallbackModern engineCallback;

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

static std::string ToUtf8(const wchar_t *text)
{
	int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
	if (size <= 1)
		return {};
	std::string result(size, '\0');
	WideCharToMultiByte(CP_UTF8, 0, text, -1, &result[0], size, NULL, NULL);
	result.resize(size - 1);
	return result;
}

static bool GetDevice(IMMDeviceCollection *collection, UINT index, OutputDevice &result)
{
	IMMDevice *device = NULL;
	if (FAILED(collection->Item(index, &device)))
		return false;

	LPWSTR id = NULL;
	if (SUCCEEDED(device->GetId(&id)))
	{
		result.id = result.name = ToUtf8(id);
		CoTaskMemFree(id);
	}

	IPropertyStore *properties = NULL;
	if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)))
	{
		PROPVARIANT name;
		PropVariantInit(&name);
		if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR)
			result.name = ToUtf8(name.pwszVal);
		PropVariantClear(&name);
		properties->Release();
	}
	device->Release();
	return !result.id.empty();
}

std::vector<OutputDevice> XAudio2SoundDriverModern::EnumDevices()
{
	std::vector<OutputDevice> devices;
	const HRESULT comInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

	IMMDeviceEnumerator *enumerator = NULL;
	if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator)))
	{
		IMMDeviceCollection *collection = NULL;
		if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)))
		{
			UINT count = 0;
			collection->GetCount(&count);
			for (UINT i = 0; i < count; i++)
			{
				OutputDevice device;
				if (GetDevice(collection, i, device))
					devices.push_back(device);
			}
			collection->Release();
		}
		enumerator->Release();
	}

	if (SUCCEEDED(comInit))
		CoUninitialize();
	return devices;
}

class MtaUsage
{
public:
	MtaUsage()
	{
		HMODULE ole32 = GetModuleHandleA("ole32.dll");
		auto increment = (HRESULT (WINAPI *)(void **))GetProcAddress(ole32, "CoIncrementMTAUsage");
		m_decrement = (HRESULT (WINAPI *)(void *))GetProcAddress(ole32, "CoDecrementMTAUsage");
		if (increment != NULL && m_decrement != NULL)
		{
			if (FAILED(increment(&m_cookie)))
				m_cookie = NULL;
			return;
		}

		CoInitializeEx(NULL, COINIT_MULTITHREADED);
	}

	~MtaUsage()
	{
		if (m_cookie != NULL)
			m_decrement(m_cookie);
	}

	MtaUsage(const MtaUsage &) = delete;
	MtaUsage &operator=(const MtaUsage &) = delete;

private:
	HRESULT (WINAPI *m_decrement)(void *) = NULL;
	void *m_cookie = NULL;
};

// Runs on a system thread
class DeviceWatcher : public IMMNotificationClient
{
public:
	explicit DeviceWatcher(XAudio2SoundDriverModern *driver) : m_driver(driver)
	{
		if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&m_enumerator)))
			m_enumerator->RegisterEndpointNotificationCallback(this);
		else
			m_enumerator = NULL;
	}

	~DeviceWatcher()
	{
		if (m_enumerator == NULL)
			return;
		m_enumerator->UnregisterEndpointNotificationCallback(this);
		m_enumerator->Release();
	}

	ULONG STDMETHODCALLTYPE AddRef() { return 1; }
	ULONG STDMETHODCALLTYPE Release() { return 1; }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out)
	{
		if (iid != __uuidof(IUnknown) && iid != __uuidof(IMMNotificationClient))
		{
			*out = NULL;
			return E_NOINTERFACE;
		}
		*out = static_cast<IMMNotificationClient *>(this);
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD state)
	{
		if (state == DEVICE_STATE_ACTIVE)
			m_driver->OnDeviceAvailable();
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR)
	{
		m_driver->OnDeviceAvailable();
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) { return S_OK; }
	HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id)
	{
		if (flow == eRender && role == eConsole && id != NULL)
			m_driver->OnDeviceAvailable();
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) { return S_OK; }

private:
	MtaUsage m_mta;
	XAudio2SoundDriverModern *m_driver;
	IMMDeviceEnumerator *m_enumerator = NULL;
};

static HRESULT CreateMaster(const std::string &device)
{
	if (device.empty())
		return g_engine->CreateMasteringVoice(&g_master);

	WCHAR id[512];
	if (!MultiByteToWideChar(CP_UTF8, 0, device.c_str(), -1, id, 512))
		return E_INVALIDARG;
	return g_engine->CreateMasteringVoice(&g_master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, id);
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

	cacheSize.store(0, std::memory_order_relaxed);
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

BOOL XAudio2SoundDriverModern::Setup(const std::string &device)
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

	cacheSize.store(0, std::memory_order_relaxed);
	interrupts = 0;

	hMutex = CreateMutex(NULL, FALSE, NULL);
#ifdef DOWS
	if (FAILED(XAudio2Create(&g_engine, 0, XAUDIO2_DEFAULT_PROCESSOR)))
#else
	if (FAILED(XAudio2Create(&g_engine)))
#endif
	{
		g_engine = NULL;
		Teardown();
		return -1;
	}

	engineCallback.driver = this;
	g_engine->RegisterForCallbacks(&engineCallback);

	if (FAILED(CreateMaster(device)))
	{
		g_master = NULL;
		Teardown();
		return -2;
	}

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
		g_source = NULL;
		Teardown();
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
	m_watcher.reset();
	Teardown();
	m_requestedFrequency = 0; // The audio thread uses it until it is stopped
}

void XAudio2SoundDriverModern::Teardown()
{
	StopAudioThread(); // It also runs without an output
	if (dllInitialized == false) return;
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
}

void XAudio2SoundDriverModern::PlayBuffer(IXAudio2SourceVoice *voice, u8* data, int bufferSize)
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
	g_queued.fetch_add(1, std::memory_order_relaxed);
	if (FAILED(voice->SubmitSourceBuffer(&xa2buff)))
		g_queued.fetch_sub(1, std::memory_order_relaxed);

	XAUDIO2_VOICE_STATE xvs;
	voice->GetState(&xvs);

	assert(xvs.BuffersQueued <= (UINT32)QUEUE_TARGET.load(std::memory_order_relaxed));

}

void XAudio2SoundDriverModern::SetFrequency(u32 Frequency)
{
	if (Frequency < 1000)
		return;

	m_requestedFrequency = Frequency;
	m_openAttempts = 0;
	Reconcile();
}

void XAudio2SoundDriverModern::Reconcile()
{
	static const std::chrono::milliseconds retryDelays[] = {
		std::chrono::milliseconds(250), std::chrono::milliseconds(1000),
		std::chrono::milliseconds(2000), std::chrono::milliseconds(5000)
	};

	if (m_requestedFrequency == 0)
		return;

	const std::string device = Configuration::getDevice();
	if (g_source != NULL && hAudioThread != NULL && !m_engineLost && m_openDevice == device && iCurFrequency == m_requestedFrequency)
		return;

	Teardown();
	m_openDevice = device;
	m_engineLost = false;

	auto retryAt = std::chrono::steady_clock::time_point::max();
	if (Setup(device) < 0)
	{
		if (m_watcher == nullptr)
			m_watcher = std::make_unique<DeviceWatcher>(this);
		if (m_openAttempts < (int)(sizeof(retryDelays) / sizeof(retryDelays[0])))
			retryAt = std::chrono::steady_clock::now() + retryDelays[m_openAttempts++];
	}
	else
	{
		m_watcher.reset();
		m_openAttempts = 0;
		g_source->FlushSourceBuffers();
		g_source->SetSourceSampleRate(m_requestedFrequency);
	}

	StartAudioThread(retryAt);
	iCurFrequency = m_requestedFrequency;
}

void XAudio2SoundDriverModern::QueueReconcile(bool deviceChanged)
{
	executor->async([this, deviceChanged]() {
		if (snd != this)
			return;
		if (deviceChanged)
			m_openAttempts = 0;
		Reconcile();
	});
}

void XAudio2SoundDriverModern::OnSamplesAdded()
{
	if (m_isStreaming.load(std::memory_order_relaxed) && g_queued.load(std::memory_order_relaxed) < QUEUE_TARGET.load(std::memory_order_relaxed) && HasSamples(cacheSize.load(std::memory_order_relaxed)))
		WakeAudioThread();
}

void XAudio2SoundDriverModern::AiUpdate(BOOL Wait)
{
	if (Wait)
		WaitMessage();
}

/*
 * A thread serves one voice for its whole life. To change the voice or the
 * frequency, the thread is stopped first and a new one is started.
 */
struct AudioThreadParams
{
	XAudio2SoundDriverModern *driver;
	IXAudio2SourceVoice *voice; // NULL to discard the samples
	u32 frequency;
	int chunkBytes;
	std::chrono::steady_clock::time_point retryAt; // When to try to open the device again
};

DWORD WINAPI XAudio2SoundDriverModern::AudioThreadProc(LPVOID lpParameter)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	const std::unique_ptr<const AudioThreadParams> params((const AudioThreadParams*)lpParameter);
	XAudio2SoundDriverModern* const driver = params->driver;
	IXAudio2SourceVoice* const voice = params->voice;
	const int chunkBytes = params->chunkBytes;
	auto retryAt = params->retryAt;
	static int idx = 0;  // TODO: This needs to be moved...
	auto silentUntil = std::chrono::steady_clock::now();

	for (;;)
	{
		uint32_t gen = g_wakeGen.load(std::memory_order_acquire);
		if (driver->bStopAudioThread)
			break;

		if (voice == NULL)
		{
			// Consume the data from the buffer + retry
			driver->LoadAiBuffer(bufferData[idx], chunkBytes);
			silentUntil += std::chrono::microseconds(chunkBytes / 4 * 1000000ull / params->frequency);
			std::this_thread::sleep_until(silentUntil);
			const auto now = std::chrono::steady_clock::now();
			if (now - silentUntil > std::chrono::milliseconds(100))
				silentUntil = now;

			if (now >= retryAt)
			{
				retryAt = std::chrono::steady_clock::time_point::max();
				driver->QueueReconcile(false);
			}
			continue;
		}

		if (g_queued.load(std::memory_order_relaxed) >= QUEUE_TARGET.load(std::memory_order_relaxed))
		{
			g_wakeGen.wait(gen);
			continue;
		}

		if (driver->m_isStreaming.load(std::memory_order_relaxed) && g_queued.load(std::memory_order_relaxed) > 1 && !driver->HasSamples(chunkBytes))
		{
			g_wakeGen.wait(gen);
			continue;
		}

		u32 len = driver->LoadAiBuffer(bufferData[idx], chunkBytes);
		if (len > 0)
		{
			driver->PlayBuffer(voice, bufferData[idx], len);
			idx = (idx + 1) % RING_SIZE;
		}
	}
	return 0;
}

void XAudio2SoundDriverModern::StartAudioThread(std::chrono::steady_clock::time_point retryAt)
{
	if (hAudioThread == NULL && m_requestedFrequency != 0)
	{
		DEBUG_OUTPUT("Audio Thread created\n");
		bStopAudioThread = false;
		const int chunkBytes = (int)(m_requestedFrequency / Configuration::getBackendFPS()) * 4;
		cacheSize.store(chunkBytes, std::memory_order_relaxed);
		auto params = std::make_unique<AudioThreadParams>(AudioThreadParams{ this, g_source, m_requestedFrequency, chunkBytes, retryAt });
		hAudioThread = CreateThread(NULL, 0, AudioThreadProc, params.get(), 0, NULL);
		if (hAudioThread != NULL)
			params.release(); // The thread frees it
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
	StartAudioThread(std::chrono::steady_clock::now());
}

// 100 - Mute to 0 - Full Volume
void XAudio2SoundDriverModern::SetVolume(u32 volume)
{
	float xaVolume = 1.0f - ((float)volume / 100.0f);
	if (g_source != NULL) g_source->SetVolume(xaVolume);
	//XAUDIO2_MAX_VOLUME_LEVEL
}


void XAudio2SoundDriverModern::OutputDeviceChanged()
{
	m_openAttempts = 0;
	Reconcile();
}

void XAudio2SoundDriverModern::OnDeviceAvailable()
{
	QueueReconcile(true);
}

void XAudio2SoundDriverModern::OnEngineLost()
{
	m_engineLost = true;
	QueueReconcile(true);
}

void __stdcall EngineCallbackModern::OnCriticalError(HRESULT Error)
{
	UNREFERENCED_PARAMETER(Error);
	if (driver != NULL)
		driver->OnEngineLost();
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
