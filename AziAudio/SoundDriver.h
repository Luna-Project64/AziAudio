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

#include <atomic>
#include <mutex>

/* strcpy() */
#include <string.h>

#include "common.h"
#include "AudioSpec.h"
#include "SoundDriverInterface.h"

#define SND_IS_NOT_EMPTY 0x4000000
#define SND_IS_FULL		 0x8000000

class SoundDriver :
	public SoundDriverInterface
{
public:

	// Buffer Management methods
	u32 LoadAiBuffer(u8 *start, u32 length); // Reads in length amount of audio bytes
	void BufferAudio();
	bool HasSamples(u32 length); // True if LoadAiBuffer can return length bytes without adding silence

	// Sound Driver Factory method
	static SoundDriver* SoundDriverFactory();

	virtual void SetVolume(u32 volume) { UNREFERENCED_PARAMETER(volume); }; // We could potentially do this ourselves within the buffer copy method
	virtual ~SoundDriver() {};

	void AI_SetFrequency(u32 Frequency);
	void AI_LenChanged(u8 *start, u32 length);
	void AI_AddSamples(u8 *start, u32 length);
	void AI_SetStreaming(bool Streaming) { m_isStreaming.store(Streaming, std::memory_order_relaxed); }
	u32 AI_ReadLength();
	void AI_Startup();
	void AI_Shutdown();
	void AI_ResetAudio();
	void AI_Update(Boolean Wait);

protected:
	virtual void OnSamplesAdded() {}; // Called on the emulation thread

	std::atomic<bool> m_isStreaming{false}; // The game gets its audio through AI_AddSamples

	// Temporary (to allow for incremental development)
	bool m_audioIsInitialized;
	bool m_isValid;

	// Mutex Handle
	std::recursive_mutex m_mutex;
	int m_updateFrequency = 0;

	// Variables for AI DMA emulation
	//int m_AI_CurrentDMABuffer; // Currently playing AI Buffer
	//int m_AI_WriteDMABuffer;   // Which set of registers will be written to
	u8 *m_AI_DMAPrimaryBuffer, *m_AI_DMASecondaryBuffer;
	u32 m_AI_DMAPrimaryBytes, m_AI_DMASecondaryBytes;

	// Variables for Buffering audio samples from AI DMA
	static const int MAX_SIZE = 44100 * 2 * 2; // Max Buffer Size (44100Hz * 16bit * Stereo)
	//static const int NUM_BUFFERS = 4; // Number of emulated buffers
	u32 m_MaxBufferSize;   // Variable size determined by Playback rate
	u32 m_CurrentReadLoc;   // Currently playing Buffer
	u32 m_CurrentWriteLoc;  // Currently writing Buffer
	u8 m_Buffer[MAX_SIZE]; // Emulated buffers
	u32 m_BufferRemaining; // Buffer remaining
	bool m_DMAEnabled;  // Sets to true when DMA is enabled
	u32 m_SamplesPerSecond;

	// Needed to smooth out the ReadLength
	u32 lastReadLength;
	u32 lastReadCount;
	u32 lastLength;

	SoundDriver(){
		m_audioIsInitialized = false;
	}
};
