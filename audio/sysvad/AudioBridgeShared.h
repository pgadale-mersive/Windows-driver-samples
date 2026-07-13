/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeShared.h

Abstract:

    Header file for common definitions shared between the SYSVAD driver
    and user-mode AudioBridgeService.

--*/

#ifndef _AUDIOBRIDGESHARED_H_
#define _AUDIOBRIDGESHARED_H_

// {E7A4B891-3C2D-4F5E-9A6B-1D8E7F3A2C45}
#define STATIC_KSPROPSETID_AudioBridge\
    0xe7a4b891, 0x3c2d, 0x4f5e, 0x9a, 0x6b, 0x1d, 0x8e, 0x7f, 0x3a, 0x2c, 0x45
DEFINE_GUIDSTRUCT("E7A4B891-3C2D-4F5E-9A6B-1D8E7F3A2C45", KSPROPSETID_AudioBridge);
#define KSPROPSETID_AudioBridge DEFINE_GUIDNAMED(KSPROPSETID_AudioBridge)

typedef enum
{
    KSPROPERTY_AUDIOBRIDGE_CONNECT,
    KSPROPERTY_AUDIOBRIDGE_DISCONNECT
} KSPROPERTY_AUDIOBRIDGE;

#define AUDIOBRIDGE_CONNECT_DATA_VERSION 1

typedef struct _AUDIOBRIDGE_CONNECT_DATA
{
    UINT32 Version;
    UINT64 SharedSectionHandleValue;
} AUDIOBRIDGE_CONNECT_DATA, *PAUDIOBRIDGE_CONNECT_DATA;

//
// Shared PCM region layout (must match AudioBridgeCommon\AudioSharedRegion.h).
//
#define AUDIO_SHARED_MAGIC              0x41425244u // "ABRD"
#define AUDIO_SHARED_LAYOUT_VERSION     1u
#define AUDIO_SHARED_SAMPLE_RATE        48000u
#define AUDIO_SHARED_CHANNELS_MONO      1u
#define AUDIO_SHARED_CHANNELS_STEREO    2u
#define AUDIO_SHARED_CHANNELS           AUDIO_SHARED_CHANNELS_STEREO // legacy default; mono+stereo accepted
#define AUDIO_SHARED_BITS_PER_SAMPLE    16u
#define AUDIO_SHARED_PCM_BUFFER_BYTES   (1024u * 1024u)

#pragma pack(push, 1)
typedef struct _SHARED_AUDIO_HEADER
{
    UINT32 MagicNumber;
    UINT32 Version;
    UINT32 SampleRate;
    UINT32 Channels;                   // Accepted: 1 (mono) or 2 (stereo)
    UINT32 BitsPerSample;
    UINT32 BufferSize;                 // PCM ring size in bytes
    UINT32 WriteOffset;                // producer write index into PCM ring
    UINT32 ReadOffset;                 // consumer read index into PCM ring
    UINT64 SharedSectionHandleValue;
} SHARED_AUDIO_HEADER, *PSHARED_AUDIO_HEADER;
#pragma pack(pop)

C_ASSERT(sizeof(SHARED_AUDIO_HEADER) == 40);

#define AUDIO_SHARED_REGION_BYTES \
    (sizeof(SHARED_AUDIO_HEADER) + AUDIO_SHARED_PCM_BUFFER_BYTES)

#endif // _AUDIOBRIDGESHARED_H_
