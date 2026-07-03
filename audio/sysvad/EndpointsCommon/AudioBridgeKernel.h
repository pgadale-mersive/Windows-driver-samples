/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeKernel.h

Abstract:

    Kernel-mode abstraction layer for the AudioBridge PCM source.

    Phase 1: stub implementation.  ReadPcm() produces silence.
    IPC integration (shared memory, ring buffer) is deferred to Phase 2.

--*/

#ifndef _SYSVAD_AUDIOBRIDGEKERNEL_H_
#define _SYSVAD_AUDIOBRIDGEKERNEL_H_

class AudioBridgeKernel
{
public:
    AudioBridgeKernel();

    _IRQL_requires_max_(PASSIVE_LEVEL)
    NTSTATUS Initialize(
        _In_ PWAVEFORMATEXTENSIBLE format);

    _IRQL_requires_max_(PASSIVE_LEVEL)
    VOID Shutdown();

    _IRQL_requires_max_(DISPATCH_LEVEL)
    ULONG ReadPcm(
        _Out_writes_bytes_(BytesRequested) PVOID Buffer,
        _In_                               ULONG BytesRequested);

    BOOLEAN IsInitialized() const
    {
        return m_Initialized;
    }

private:
    BOOLEAN               m_Initialized;
    PWAVEFORMATEXTENSIBLE m_Format;
};

#endif // _SYSVAD_AUDIOBRIDGEKERNEL_H_

