/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeKernel.h

Abstract:

    Kernel-mode abstraction layer for the AudioBridge PCM source.

    Phase 1: silence stub — ReadPcm() produces silence.
    Phase 2: context and API expanded; shared-memory mapping deferred to Phase 3.
    Phase 4: ObReferenceObjectByHandle on the IOCTL-caller's section handle.
    Phase 5: MmMapViewInSystemSpace in Connect(); unmap in Disconnect().
    Phase 6: verify and log mapped shared-memory header in Connect().
    Phase 7: ReadPcm drains the mapped ring when Connected; otherwise silence.

--*/

#ifndef _SYSVAD_AUDIOBRIDGEKERNEL_H_
#define _SYSVAD_AUDIOBRIDGEKERNEL_H_

#include "AudioBridgeShared.h"

//
// Per-connection context carried by AudioBridgeKernel.
//
struct AudioBridgeContext
{
    bool               Connected;

    UINT32             ConnectVersion;
    UINT64             SharedSectionHandleValue;

    HANDLE             SectionHandle;
    PVOID              SectionObject;
    PVOID              MappedView;
    SIZE_T             MappedViewSize;
    PMDL               SectionMdl;
    PSHARED_AUDIO_HEADER Header;
    PUCHAR             AudioData;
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
    // References the IOCTL-caller section handle, maps the section into system
    // space, and stores the mapped base address.  PCM read is deferred.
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
    // Reads PCM from the mapped shared ring when connected; otherwise silence.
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
    //
    // Spinlock helpers — non-paged because KeAcquireSpinLock raises IRQL to
    // DISPATCH_LEVEL.
    //
    _IRQL_requires_max_(DISPATCH_LEVEL)
    VOID PublishContextUnderLock(
        _In_ const AudioBridgeContext* PendingContext);

    _IRQL_requires_max_(DISPATCH_LEVEL)
    VOID DetachContextUnderLock(
        _Out_ PVOID* MappedView,
        _Out_ PVOID* SectionObject,
        _Out_ PMDL*  SectionMdl);

    BOOLEAN               m_Initialized;
    PWAVEFORMATEXTENSIBLE m_Format;
    AudioBridgeContext    m_Context;
    KSPIN_LOCK            m_ContextLock;

    // Diagnostic counters for ReadPcm() — logging only; no behavior change.
    ULONG64               m_ReadPcmCallCount;
    ULONG64               m_ReadPcmUnderrunCount;
    ULONG64               m_ReadPcmBytesReadTotal;
};

#endif // _SYSVAD_AUDIOBRIDGEKERNEL_H_

