/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeKernel.cpp

Abstract:

    Kernel-mode abstraction layer for the AudioBridge PCM source.

    Phase 1: silence stub — ReadPcm() produces silence.
    Phase 2: context and API expanded; shared-memory mapping deferred to Phase 3.

--*/

#include <sysvad.h>
#include "AudioBridgeKernel.h"

//=============================================================================
#pragma code_seg("PAGE")
AudioBridgeKernel::AudioBridgeKernel()
    : m_Initialized(FALSE),
      m_Format(NULL),
      m_Context()
{
    PAGED_CODE();

    m_Context.Connected     = false;
    m_Context.SectionHandle = nullptr;
    m_Context.SectionObject = nullptr;
    m_Context.MappedView    = nullptr;
    m_Context.Header        = nullptr;
    m_Context.AudioData     = nullptr;
}

//=============================================================================
#pragma code_seg("PAGE")
NTSTATUS
AudioBridgeKernel::Initialize(
    _In_ PWAVEFORMATEXTENSIBLE WaveFormat)
{
    PAGED_CODE();

    if (WaveFormat == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    m_Format = WaveFormat;

    //
    // Reset the entire context so a fresh Connect() starts from a clean slate.
    //
    m_Context.Connected     = false;
    m_Context.SectionHandle = nullptr;
    m_Context.SectionObject = nullptr;
    m_Context.MappedView    = nullptr;
    m_Context.Header        = nullptr;
    m_Context.AudioData     = nullptr;

    m_Initialized = TRUE;

    return STATUS_SUCCESS;
}

//=============================================================================
#pragma code_seg("PAGE")
VOID
AudioBridgeKernel::Shutdown()
{
    PAGED_CODE();

    Disconnect();

    m_Format      = NULL;
    m_Initialized = FALSE;
}

//=============================================================================
//
// Connect
//
// Phase 2 stub: stores the caller-supplied handle and marks the bridge as
// connected.  No kernel APIs are called; the handle is not validated,
// dereferenced, or mapped.  Full implementation is deferred to Phase 3.
//
#pragma code_seg("PAGE")
NTSTATUS
AudioBridgeKernel::Connect(
    _In_ HANDLE SectionHandle)
{
    PAGED_CODE();

    m_Context.SectionHandle = SectionHandle;
    m_Context.Connected     = true;

    DPF(D_TERSE, ("AudioBridgeKernel::Connect: bridge connected (handle stored, mapping deferred to Phase 3)"));

    return STATUS_SUCCESS;
}

//=============================================================================
//
// Disconnect
//
// Resets every context field.  Safe to call when not connected.
// Called from Shutdown() and from the IOCTL_AUDIOBRIDGE_DISCONNECT handler.
//
#pragma code_seg("PAGE")
VOID
AudioBridgeKernel::Disconnect()
{
    PAGED_CODE();

    m_Context.Connected     = false;
    m_Context.SectionHandle = nullptr;
    m_Context.SectionObject = nullptr;
    m_Context.MappedView    = nullptr;
    m_Context.Header        = nullptr;
    m_Context.AudioData     = nullptr;

    DPF(D_TERSE, ("AudioBridgeKernel::Disconnect: bridge context reset"));
}

//=============================================================================
//
// ReadPcm
//
// Called from WriteBytes() at DISPATCH_LEVEL — must remain in non-paged pool.
//
// Phase 2 behavior:
//   - Connected == false : return silence (unchanged from Phase 1).
//   - Connected == true  : return silence.
//     TODO(Phase 3): read PCM from the shared-memory ring via m_Context.AudioData
//     and m_Context.Header once MmMapViewInSystemSpace + MDL locking are in place.
//
#pragma code_seg()
NTSTATUS
AudioBridgeKernel::ReadPcm(
    _Out_writes_bytes_(BytesRequested) PVOID Buffer,
    _In_                               ULONG BytesRequested)
{
    if (!m_Initialized)
    {
        return STATUS_UNSUCCESSFUL;
    }

    //
    // Both paths produce silence for now.
    // The Connected branch is the future integration point.
    //
    RtlZeroMemory(Buffer, BytesRequested);

    return STATUS_SUCCESS;
}
