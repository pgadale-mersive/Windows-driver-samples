/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeKernel.cpp

Abstract:

    Kernel-mode abstraction layer for the AudioBridge PCM source.

    Phase 1: stub implementation.  ReadPcm() produces silence.
    IPC integration (shared memory, ring buffer) is deferred to Phase 2.

--*/

#include <sysvad.h>
#include "AudioBridgeKernel.h"

//=============================================================================
#pragma code_seg("PAGE")
AudioBridgeKernel::AudioBridgeKernel()
    : m_Initialized(FALSE),
      m_Format(NULL)
{
    PAGED_CODE();
}

//=============================================================================
#pragma code_seg("PAGE")
NTSTATUS
AudioBridgeKernel::Initialize(
    _In_ PWAVEFORMATEXTENSIBLE format)
{
    PAGED_CODE();

    if (format == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    m_Format      = format;
    m_Initialized = TRUE;

    return STATUS_SUCCESS;
}

//=============================================================================
#pragma code_seg("PAGE")
VOID
AudioBridgeKernel::Shutdown()
{
    PAGED_CODE();

    m_Format      = NULL;
    m_Initialized = FALSE;
}

//=============================================================================
// ReadPcm must remain in non-paged pool: called from WriteBytes() at
// DISPATCH_LEVEL inside the DPC timer callback.
//
#pragma code_seg()
ULONG
AudioBridgeKernel::ReadPcm(
    _Out_writes_bytes_(BytesRequested) PVOID Buffer,
    _In_                               ULONG BytesRequested)
{
    if (!m_Initialized)
    {
        return 0;
    }

    RtlZeroMemory(Buffer, BytesRequested);

    return BytesRequested;
}
