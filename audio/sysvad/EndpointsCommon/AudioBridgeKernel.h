/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeKernel.h

Abstract:

    Kernel-mode abstraction layer for the AudioBridge PCM source.

    Phase 1: silence stub — ReadPcm() produces silence.
    Phase 2: context and API expanded; shared-memory mapping deferred to Phase 3.
    Phase 4: ObReferenceObjectByHandle on the IOCTL-caller's section handle;
             section mapping and PCM read remain deferred.

--*/

#ifndef _SYSVAD_AUDIOBRIDGEKERNEL_H_
#define _SYSVAD_AUDIOBRIDGEKERNEL_H_

#include "AudioBridgeShared.h"

//
// Forward declaration.  The full definition lives in AudioBridgeShared.h and
// is included only by the translation units that actually use the fields.
//
struct SharedAudioHeader;

//
// Per-connection context carried by AudioBridgeKernel.
// SectionObject is obtained via ObReferenceObjectByHandle in the IOCTL-caller's
// process context.  MappedView / Header / AudioData are populated in a later phase.
//
struct AudioBridgeContext
{
    bool              Connected;                // true after section object is referenced

    UINT32            ConnectVersion;
    UINT64            SharedSectionHandleValue; // raw value from CONNECT payload

    HANDLE            SectionHandle;            // IOCTL-caller user-mode section handle
    PVOID             SectionObject;            // referenced SECTION object (ObDereference on disconnect)
    PVOID             MappedView;               // kernel VA of the mapped section (future phase)
    SharedAudioHeader* Header;                  // typed overlay of the start of MappedView
    PUCHAR            AudioData;                // pointer to the PCM ring inside MappedView
};

//=============================================================================
//
// AudioBridgeKernel
//
// Lifetime: one instance per CMiniportWaveRTStream capture stream.
//
// Thread / IRQL contract:
//   Initialize, Shutdown, Connect, Disconnect — PASSIVE_LEVEL
//   ReadPcm                                   — any level (non-paged)
//   IsInitialized, IsConnected                — any level (inline, non-paged)
//
//=============================================================================
class AudioBridgeKernel
{
public:
    AudioBridgeKernel();

    //
    // Called once from CMiniportWaveRTStream::Init() for capture streams.
    // Stores the wave format and resets the bridge context.
    //
    _IRQL_requires_max_(PASSIVE_LEVEL)
    NTSTATUS Initialize(
        _In_ PWAVEFORMATEXTENSIBLE WaveFormat);

    //
    // Called from CMiniportWaveRTStream destructor.
    // Calls Disconnect() then clears the wave format.
    //
    _IRQL_requires_max_(PASSIVE_LEVEL)
    VOID Shutdown();

    //
    // References the user-mode section handle supplied in the CONNECT payload.
    // The handle must be valid in the IOCTL-calling process.  No mapping is performed.
    //
    _IRQL_requires_max_(PASSIVE_LEVEL)
    NTSTATUS Connect(
        _In_ const AUDIOBRIDGE_CONNECT_DATA* ConnectData);

    //
    // Called from the IOCTL_AUDIOBRIDGE_DISCONNECT handler or Shutdown().
    // Releases any referenced section object and clears connection state.
    // Safe to call when not connected.
    //
    _IRQL_requires_max_(PASSIVE_LEVEL)
    VOID Disconnect();

    //
    // Called from WriteBytes() at DISPATCH_LEVEL.
    // Returns silence regardless of connection state until mapping is implemented.
    //
    _IRQL_requires_max_(DISPATCH_LEVEL)
    NTSTATUS ReadPcm(
        _Out_writes_bytes_(BytesRequested) PVOID Buffer,
        _In_                               ULONG BytesRequested);

    //
    // Returns TRUE when Initialize() has been called successfully.
    // Inline so it can be called at any IRQL without a code-segment violation.
    //
    BOOLEAN IsInitialized() const
    {
        return m_Initialized;
    }

    //
    // Returns true when the bridge is connected to AudioBridgeService.
    // Inline — callable at any IRQL.
    //
    bool IsConnected() const
    {
        return m_Context.Connected;
    }

private:
    BOOLEAN               m_Initialized;
    PWAVEFORMATEXTENSIBLE m_Format;
    AudioBridgeContext    m_Context;
};

#endif // _SYSVAD_AUDIOBRIDGEKERNEL_H_

