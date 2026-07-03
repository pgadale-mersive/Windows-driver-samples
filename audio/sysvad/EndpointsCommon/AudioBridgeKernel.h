/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeKernel.h

Abstract:

    Kernel-mode abstraction layer for the AudioBridge PCM source.

    Phase 1: silence stub — ReadPcm() produces silence.
    Phase 2: context and API expanded; shared-memory mapping deferred to Phase 3.

--*/

#ifndef _SYSVAD_AUDIOBRIDGEKERNEL_H_
#define _SYSVAD_AUDIOBRIDGEKERNEL_H_

//
// Forward declaration.  The full definition lives in AudioBridgeShared.h and
// is included only by the translation units that actually use the fields.
//
struct SharedAudioHeader;

//
// Per-connection context carried by AudioBridgeKernel.
// All pointer fields are populated in Phase 3 when shared-memory mapping is
// implemented.  For now they remain nullptr after Connect().
//
struct AudioBridgeContext
{
    bool              Connected;      // true after a successful Connect()

    HANDLE            SectionHandle;  // raw handle passed in from AudioBridgeService
    PVOID             SectionObject;  // kernel object pointer (Phase 3: ObReferenceObjectByHandle)
    PVOID             MappedView;     // kernel VA of the mapped section (Phase 3: MmMapViewInSystemSpace)
    SharedAudioHeader* Header;        // typed overlay of the start of MappedView
    PUCHAR            AudioData;      // pointer to the PCM ring inside MappedView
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
    // Called from the IOCTL_AUDIOBRIDGE_CONNECT handler (Phase 3).
    // Phase 2 stub: stores the handle and marks Connected = true.
    // Does NOT map the section or dereference the handle.
    //
    _IRQL_requires_max_(PASSIVE_LEVEL)
    NTSTATUS Connect(
        _In_ HANDLE SectionHandle);

    //
    // Called from the IOCTL_AUDIOBRIDGE_DISCONNECT handler or Shutdown().
    // Resets all context fields to null/false.
    // Safe to call when not connected.
    //
    _IRQL_requires_max_(PASSIVE_LEVEL)
    VOID Disconnect();

    //
    // Called from WriteBytes() at DISPATCH_LEVEL.
    // Phase 2: always returns silence regardless of connection state.
    // Phase 3: reads PCM from the shared-memory ring when Connected == true.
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

