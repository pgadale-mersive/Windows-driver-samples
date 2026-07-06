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

#endif // _AUDIOBRIDGESHARED_H_
