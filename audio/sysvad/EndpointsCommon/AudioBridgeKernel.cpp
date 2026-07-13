/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeKernel.cpp

Abstract:

    Kernel-mode abstraction layer for the AudioBridge PCM source.

    Phase 5: ObReferenceObjectByHandle + MmMapViewInSystemSpace in Connect();
             MmUnmapViewInSystemSpace + ObDereferenceObject in Disconnect().
    Phase 7: ReadPcm drains the mapped ring when Connected; otherwise silence.
             Diagnostic logging for ReadOffset / bytesRead / underruns.

--*/

#include <sysvad.h>
#include "AudioBridgeKernel.h"
#include "AudioBridgeShared.h"

// Verbose operational spam (ReadPcm counters, NOT CONNECTED, header dumps).
#ifndef AUDIO_BRIDGE_KERNEL_DEBUG
#define AUDIO_BRIDGE_KERNEL_DEBUG 0
#endif

// Temporary bit-perfect PCM sample dumps (every 500th successful read).
#ifndef AUDIO_BRIDGE_PCM_VERIFY
#define AUDIO_BRIDGE_PCM_VERIFY 1
#endif

#define AUDIO_BRIDGE_PCM_VERIFY_INTERVAL 500ULL

namespace
{
typedef NTSTATUS (NTAPI *PFN_MM_MAP_VIEW_IN_SYSTEM_SPACE)(
    _In_  PVOID    Section,
    _Out_ PVOID*   MappedBase,
    _Out_ PSIZE_T  ViewSize);

typedef VOID (NTAPI *PFN_MM_UNMAP_VIEW_IN_SYSTEM_SPACE)(
    _In_ PVOID MappedBase);

POBJECT_TYPE*
GetMmSectionObjectType()
{
    static POBJECT_TYPE* sectionObjectType = NULL;
    static BOOLEAN       resolved          = FALSE;

    if (!resolved)
    {
        UNICODE_STRING routineName;
        RtlInitUnicodeString(&routineName, L"MmSectionObjectType");
        sectionObjectType =
            reinterpret_cast<POBJECT_TYPE*>(MmGetSystemRoutineAddress(&routineName));
        resolved = TRUE;
    }

    return sectionObjectType;
}

PFN_MM_MAP_VIEW_IN_SYSTEM_SPACE
GetMmMapViewInSystemSpace()
{
    static PFN_MM_MAP_VIEW_IN_SYSTEM_SPACE mapRoutine = NULL;
    static BOOLEAN                         resolved   = FALSE;

    if (!resolved)
    {
        UNICODE_STRING routineName;
        RtlInitUnicodeString(&routineName, L"MmMapViewInSystemSpace");
        mapRoutine = reinterpret_cast<PFN_MM_MAP_VIEW_IN_SYSTEM_SPACE>(
            MmGetSystemRoutineAddress(&routineName));
        resolved = TRUE;
    }

    return mapRoutine;
}

PFN_MM_UNMAP_VIEW_IN_SYSTEM_SPACE
GetMmUnmapViewInSystemSpace()
{
    static PFN_MM_UNMAP_VIEW_IN_SYSTEM_SPACE unmapRoutine = NULL;
    static BOOLEAN                           resolved     = FALSE;

    if (!resolved)
    {
        UNICODE_STRING routineName;
        RtlInitUnicodeString(&routineName, L"MmUnmapViewInSystemSpace");
        unmapRoutine = reinterpret_cast<PFN_MM_UNMAP_VIEW_IN_SYSTEM_SPACE>(
            MmGetSystemRoutineAddress(&routineName));
        resolved = TRUE;
    }

    return unmapRoutine;
}

#pragma code_seg()
UINT32
AudioDataAvailable(
    _In_ UINT32 WriteOffset,
    _In_ UINT32 ReadOffset,
    _In_ UINT32 BufferSize)
{
    if (BufferSize == 0)
    {
        return 0;
    }

    if (WriteOffset >= ReadOffset)
    {
        return WriteOffset - ReadOffset;
    }

    return BufferSize - ReadOffset + WriteOffset;
}

#pragma code_seg()
VOID
ResetConnectContext(
    _Inout_ AudioBridgeContext* Context)
{
    Context->Connected                = false;
    Context->ConnectVersion           = 0;
    Context->SharedSectionHandleValue = 0;
    Context->SectionHandle            = NULL;
    Context->SectionObject            = NULL;
    Context->MappedView               = NULL;
    Context->MappedViewSize           = 0;
    Context->SectionMdl               = NULL;
    Context->Header                   = NULL;
    Context->AudioData                = NULL;
}

#pragma code_seg("PAGE")
NTSTATUS
VerifyAndLogMappedHeader(
    _Inout_ AudioBridgeContext* Context)
{
    if (Context == NULL || Context->MappedView == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Context->MappedViewSize < sizeof(SHARED_AUDIO_HEADER))
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel Mapped Header: view too small (%Iu bytes, need %Iu)",
            Context->MappedViewSize,
            static_cast<SIZE_T>(sizeof(SHARED_AUDIO_HEADER)));
        return STATUS_INVALID_BUFFER_SIZE;
    }

    PSHARED_AUDIO_HEADER header =
        reinterpret_cast<PSHARED_AUDIO_HEADER>(Context->MappedView);

    const UINT32 ringBufferSize = header->BufferSize;
    const SIZE_T expectedRegionBytes =
        static_cast<SIZE_T>(sizeof(SHARED_AUDIO_HEADER)) +
        static_cast<SIZE_T>(ringBufferSize);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_INFO_LEVEL,
        "AudioBridgeKernel Mapped Header verification "
        "SampleRate=%u Channels=%u BitsPerSample=%u RingBufferSize=%u\n",
        header->SampleRate,
        header->Channels,
        header->BitsPerSample,
        ringBufferSize);

#if AUDIO_BRIDGE_KERNEL_DEBUG
    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel Mapped Header");

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "Magic = 0x%08X",
        header->MagicNumber);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "Version = %u",
        header->Version);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "SampleRate = %u",
        header->SampleRate);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "Channels = %u",
        header->Channels);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "BitsPerSample = %u",
        header->BitsPerSample);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "TotalBufferSize = %Iu",
        Context->MappedViewSize);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "RingBufferSize = %u",
        ringBufferSize);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "WriteIndex = %u",
        header->WriteOffset);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "ReadIndex = %u",
        header->ReadOffset);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "SharedSectionHandleValue = 0x%I64x",
        header->SharedSectionHandleValue);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "Expected region bytes = %Iu",
        expectedRegionBytes);
#endif

    NTSTATUS verifyStatus = STATUS_SUCCESS;

    if (header->MagicNumber != AUDIO_SHARED_MAGIC)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header: Magic mismatch (expected 0x%08X)",
            AUDIO_SHARED_MAGIC);
        verifyStatus = STATUS_DATA_ERROR;
    }

    if (header->Version != AUDIO_SHARED_LAYOUT_VERSION)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header: Version mismatch (expected %u)",
            AUDIO_SHARED_LAYOUT_VERSION);
        verifyStatus = STATUS_DATA_ERROR;
    }

    if (header->SampleRate != AUDIO_SHARED_SAMPLE_RATE)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header: SampleRate mismatch (expected %u)",
            AUDIO_SHARED_SAMPLE_RATE);
        verifyStatus = STATUS_DATA_ERROR;
    }

    if (header->Channels != AUDIO_SHARED_CHANNELS)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header: Channels mismatch (expected %u)",
            AUDIO_SHARED_CHANNELS);
        verifyStatus = STATUS_DATA_ERROR;
    }

    if (header->BitsPerSample != AUDIO_SHARED_BITS_PER_SAMPLE)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header: BitsPerSample mismatch (expected %u)",
            AUDIO_SHARED_BITS_PER_SAMPLE);
        verifyStatus = STATUS_DATA_ERROR;
    }

    if (ringBufferSize != AUDIO_SHARED_PCM_BUFFER_BYTES)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header: RingBufferSize mismatch (expected %u)",
            AUDIO_SHARED_PCM_BUFFER_BYTES);
        verifyStatus = STATUS_DATA_ERROR;
    }

    if (Context->MappedViewSize < expectedRegionBytes)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header: mapped view smaller than header + ring (%Iu < %Iu)",
            Context->MappedViewSize,
            expectedRegionBytes);
        verifyStatus = STATUS_INVALID_BUFFER_SIZE;
    }

    if (ringBufferSize > 0 &&
        (header->WriteOffset >= ringBufferSize || header->ReadOffset >= ringBufferSize))
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header: ring index out of range (WriteIndex=%u ReadIndex=%u RingBufferSize=%u)",
            header->WriteOffset,
            header->ReadOffset,
            ringBufferSize);
        verifyStatus = STATUS_DATA_ERROR;
    }

    if (!NT_SUCCESS(verifyStatus))
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel Mapped Header verification failed, NTSTATUS = 0x%08X",
            verifyStatus);
        return verifyStatus;
    }

    Context->Header    = header;
    Context->AudioData =
        reinterpret_cast<PUCHAR>(header) + sizeof(SHARED_AUDIO_HEADER);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel Mapped Header verification passed");

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioData = %p",
        Context->AudioData);

    return STATUS_SUCCESS;
}

#pragma code_seg("PAGE")
NTSTATUS
LockMappedSectionPages(
    _Inout_ AudioBridgeContext* Context)
{
    PAGED_CODE();

    if (Context == NULL ||
        Context->MappedView == NULL ||
        Context->MappedViewSize == 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Context->MappedViewSize > MAXULONG)
    {
        return STATUS_INVALID_BUFFER_SIZE;
    }

    PMDL mdl = IoAllocateMdl(
        Context->MappedView,
        static_cast<ULONG>(Context->MappedViewSize),
        FALSE,
        FALSE,
        NULL);

    if (mdl == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NTSTATUS lockStatus = STATUS_SUCCESS;

    __try
    {
        MmProbeAndLockPages(mdl, KernelMode, IoModifyAccess);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        lockStatus = GetExceptionCode();
    }

    if (!NT_SUCCESS(lockStatus))
    {
        IoFreeMdl(mdl);
        return lockStatus;
    }

    PVOID lockedBase = MmGetSystemAddressForMdlSafe(mdl, NormalPagePriority);
    if (lockedBase == NULL)
    {
        MmUnlockPages(mdl);
        IoFreeMdl(mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Context->SectionMdl = mdl;
    Context->Header =
        reinterpret_cast<PSHARED_AUDIO_HEADER>(lockedBase);
    Context->AudioData =
        reinterpret_cast<PUCHAR>(lockedBase) + sizeof(SHARED_AUDIO_HEADER);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect() locked section pages, system base = %p",
        lockedBase);

    return STATUS_SUCCESS;
}
}

//=============================================================================
#pragma code_seg("PAGE")
AudioBridgeKernel::AudioBridgeKernel()
    : m_Initialized(FALSE),
      m_Format(NULL),
      m_Context(),
      m_ReadPcmCallCount(0),
      m_ReadPcmUnderrunCount(0),
      m_ReadPcmBytesReadTotal(0)
{
    PAGED_CODE();

    KeInitializeSpinLock(&m_ContextLock);
    ResetConnectContext(&m_Context);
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

    ResetConnectContext(&m_Context);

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
// 1. ObReferenceObjectByHandle on the IOCTL-caller section handle.
// 2. MmMapViewInSystemSpace on the referenced SECTION object.
//
#pragma code_seg("PAGE")
NTSTATUS
AudioBridgeKernel::Connect(
    _In_ const AUDIOBRIDGE_CONNECT_DATA* ConnectData)
{
    PAGED_CODE();

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect entered");

    if (ConnectData == NULL)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() ConnectData is NULL");
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_INVALID_PARAMETER");
        return STATUS_INVALID_PARAMETER;
    }

    if (ConnectData->Version != AUDIOBRIDGE_CONNECT_DATA_VERSION)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() unsupported Version = %u",
            ConnectData->Version);
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_INVALID_PARAMETER");
        return STATUS_INVALID_PARAMETER;
    }

    if (ConnectData->SharedSectionHandleValue == 0)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() SharedSectionHandleValue is zero");
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_INVALID_HANDLE");
        return STATUS_INVALID_HANDLE;
    }

    // Idempotent refresh: same section handle already mapped on this stream.
    // Lets user-mode probe CONNECT without remapping mid-session.
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&m_ContextLock, &oldIrql);
        const BOOLEAN alreadyConnected =
            m_Context.Connected &&
            m_Context.SharedSectionHandleValue ==
                ConnectData->SharedSectionHandleValue &&
            m_Context.Header != NULL &&
            m_Context.AudioData != NULL;
        KeReleaseSpinLock(&m_ContextLock, oldIrql);

        if (alreadyConnected)
        {
            DbgPrintEx(
                DPFLTR_DEFAULT_ID,
                DPFLTR_INFO_LEVEL,
                "AudioBridgeKernel::Connect already connected (same handle) — no-op\n");
            return STATUS_SUCCESS;
        }
    }

    Disconnect();

    AudioBridgeContext pendingContext;
    RtlZeroMemory(&pendingContext, sizeof(pendingContext));

    pendingContext.ConnectVersion           = ConnectData->Version;
    pendingContext.SharedSectionHandleValue = ConnectData->SharedSectionHandleValue;
    pendingContext.SectionHandle            =
        reinterpret_cast<HANDLE>(ConnectData->SharedSectionHandleValue);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "Version = %u",
        pendingContext.ConnectVersion);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "Received handle = 0x%p",
        pendingContext.SectionHandle);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect ObReferenceObjectByHandle");

    POBJECT_TYPE* sectionObjectType = GetMmSectionObjectType();
    if (sectionObjectType == NULL || *sectionObjectType == NULL)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() MmSectionObjectType is unavailable");
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_PROCEDURE_NOT_FOUND");

        return STATUS_PROCEDURE_NOT_FOUND;
    }

    PVOID sectionObject = NULL;
    const NTSTATUS referenceStatus = ObReferenceObjectByHandle(
        pendingContext.SectionHandle,
        SECTION_MAP_READ | SECTION_MAP_WRITE,
        *sectionObjectType,
        UserMode,
        &sectionObject,
        NULL);

    if (!NT_SUCCESS(referenceStatus))
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() ObReferenceObjectByHandle failed, NTSTATUS = 0x%08X",
            referenceStatus);
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_0x%08X",
            referenceStatus);

        return referenceStatus;
    }

    pendingContext.SectionObject = sectionObject;

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect() ObReferenceObjectByHandle succeeded");

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "SectionObject = %p",
        pendingContext.SectionObject);

    PVOID mappedView = NULL;
    SIZE_T viewSize  = 0;

    PFN_MM_MAP_VIEW_IN_SYSTEM_SPACE mapRoutine = GetMmMapViewInSystemSpace();
    if (mapRoutine == NULL)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() MmMapViewInSystemSpace is unavailable");
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_PROCEDURE_NOT_FOUND");

        ObDereferenceObject(pendingContext.SectionObject);
        return STATUS_PROCEDURE_NOT_FOUND;
    }

    // Map step uses MmMapViewInSystemSpace (milestone label matches expected CONNECT log).
    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect ZwMapViewOfSection");

    const NTSTATUS mapStatus = mapRoutine(
        pendingContext.SectionObject,
        &mappedView,
        &viewSize);

    if (!NT_SUCCESS(mapStatus))
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() MmMapViewInSystemSpace failed, NTSTATUS = 0x%08X",
            mapStatus);
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_0x%08X",
            mapStatus);

        ObDereferenceObject(pendingContext.SectionObject);
        return mapStatus;
    }

    pendingContext.MappedView     = mappedView;
    pendingContext.MappedViewSize = viewSize;

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect() MmMapViewInSystemSpace succeeded");

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "MappedView = %p",
        pendingContext.MappedView);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "MappedViewSize = %Iu",
        pendingContext.MappedViewSize);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect VerifyHeader");

    const NTSTATUS verifyStatus = VerifyAndLogMappedHeader(&pendingContext);
    if (!NT_SUCCESS(verifyStatus))
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_0x%08X",
            verifyStatus);

        PFN_MM_UNMAP_VIEW_IN_SYSTEM_SPACE unmapRoutine = GetMmUnmapViewInSystemSpace();
        if (unmapRoutine != NULL)
        {
            unmapRoutine(pendingContext.MappedView);
        }

        ObDereferenceObject(pendingContext.SectionObject);
        return verifyStatus;
    }

    const NTSTATUS lockStatus = LockMappedSectionPages(&pendingContext);
    if (!NT_SUCCESS(lockStatus))
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() LockMappedSectionPages failed, NTSTATUS = 0x%08X",
            lockStatus);
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect returning STATUS_0x%08X",
            lockStatus);

        PFN_MM_UNMAP_VIEW_IN_SYSTEM_SPACE unmapRoutine = GetMmUnmapViewInSystemSpace();
        if (unmapRoutine != NULL)
        {
            unmapRoutine(pendingContext.MappedView);
        }

        ObDereferenceObject(pendingContext.SectionObject);
        return lockStatus;
    }

    pendingContext.Connected = true;

    // Fresh session: empty ring, no stale PCM from a prior capture client.
    if (pendingContext.Header != NULL && pendingContext.AudioData != NULL &&
        pendingContext.Header->BufferSize > 0)
    {
        RtlZeroMemory(
            pendingContext.AudioData,
            pendingContext.Header->BufferSize);
        WriteULongRelease(
            reinterpret_cast<volatile ULONG*>(&pendingContext.Header->WriteOffset),
            0);
        WriteULongRelease(
            reinterpret_cast<volatile ULONG*>(&pendingContext.Header->ReadOffset),
            0);

        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel::Connect ring reset (ReadOffset=0 WriteOffset=0)\n");
    }

    m_ReadPcmCallCount = 0;
    m_ReadPcmUnderrunCount = 0;
    m_ReadPcmBytesReadTotal = 0;

    PublishContextUnderLock(&pendingContext);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_INFO_LEVEL,
        "AudioBridgeKernel::Connect returning STATUS_SUCCESS\n");

    return STATUS_SUCCESS;
}

//=============================================================================
//
// Disconnect
//
// 1. Detach context under spinlock (non-paged).
// 2. MmUnmapViewInSystemSpace / ObDereferenceObject at PASSIVE_LEVEL.
//
#pragma code_seg("PAGE")
VOID
AudioBridgeKernel::Disconnect()
{
    PAGED_CODE();

    PVOID mappedView    = NULL;
    PVOID sectionObject = NULL;
    PMDL  sectionMdl    = NULL;

    // Detach first so ReadPcm immediately sees Connected=false.
    DetachContextUnderLock(&mappedView, &sectionObject, &sectionMdl);

    m_ReadPcmCallCount = 0;
    m_ReadPcmUnderrunCount = 0;
    m_ReadPcmBytesReadTotal = 0;

    // Clear shared ring before unmap so the next CONNECT starts empty.
    if (mappedView != NULL)
    {
        PSHARED_AUDIO_HEADER header =
            reinterpret_cast<PSHARED_AUDIO_HEADER>(mappedView);
        if (header->BufferSize > 0)
        {
            PUCHAR audioData =
                reinterpret_cast<PUCHAR>(header) + sizeof(SHARED_AUDIO_HEADER);
            RtlZeroMemory(audioData, header->BufferSize);
            WriteULongRelease(
                reinterpret_cast<volatile ULONG*>(&header->WriteOffset),
                0);
            WriteULongRelease(
                reinterpret_cast<volatile ULONG*>(&header->ReadOffset),
                0);
        }
    }

    if (sectionMdl != NULL)
    {
#if AUDIO_BRIDGE_KERNEL_DEBUG
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Disconnect() unlocking section MDL = %p",
            sectionMdl);
#endif

        MmUnlockPages(sectionMdl);
        IoFreeMdl(sectionMdl);
    }

    if (mappedView != NULL)
    {
        PFN_MM_UNMAP_VIEW_IN_SYSTEM_SPACE unmapRoutine = GetMmUnmapViewInSystemSpace();
        if (unmapRoutine != NULL)
        {
#if AUDIO_BRIDGE_KERNEL_DEBUG
            DbgPrintEx(
                DPFLTR_DEFAULT_ID,
                DPFLTR_TRACE_LEVEL,
                "AudioBridgeKernel::Disconnect() unmapping MappedView = %p",
                mappedView);
#endif

            unmapRoutine(mappedView);
        }
        else
        {
            DbgPrintEx(
                DPFLTR_DEFAULT_ID,
                DPFLTR_INFO_LEVEL,
                "AudioBridgeKernel::Disconnect() MmUnmapViewInSystemSpace is unavailable\n");
        }
    }

    if (sectionObject != NULL)
    {
#if AUDIO_BRIDGE_KERNEL_DEBUG
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Disconnect() releasing SectionObject = %p",
            sectionObject);
#endif

        ObDereferenceObject(sectionObject);
    }

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_INFO_LEVEL,
        "AudioBridgeKernel::Disconnect complete (Connected=false, ring cleared)\n");
}

//=============================================================================
#pragma code_seg()
VOID
AudioBridgeKernel::PublishContextUnderLock(
    _In_ const AudioBridgeContext* PendingContext)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&m_ContextLock, &oldIrql);
    m_Context = *PendingContext;
    KeReleaseSpinLock(&m_ContextLock, oldIrql);
}

#pragma code_seg()
VOID
AudioBridgeKernel::DetachContextUnderLock(
    _Out_ PVOID* MappedView,
    _Out_ PVOID* SectionObject,
    _Out_ PMDL*  SectionMdl)
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&m_ContextLock, &oldIrql);

    *MappedView    = m_Context.MappedView;
    *SectionObject = m_Context.SectionObject;
    *SectionMdl    = m_Context.SectionMdl;
    ResetConnectContext(&m_Context);

    KeReleaseSpinLock(&m_ContextLock, oldIrql);
}

//=============================================================================
//
// ReadPcm
//
// Called from WriteBytes() at DISPATCH_LEVEL — must remain in non-paged pool.
//
// When Connected: copies from the shared ring and advances ReadOffset.
// When not Connected: fills silence and does NOT touch ReadOffset.
//
#pragma code_seg()
NTSTATUS
AudioBridgeKernel::ReadPcm(
    _Out_writes_bytes_(BytesRequested) PVOID Buffer,
    _In_                               ULONG BytesRequested)
{
    if (!m_Initialized || Buffer == NULL || BytesRequested == 0)
    {
        if (Buffer != NULL && BytesRequested > 0)
        {
            RtlZeroMemory(Buffer, BytesRequested);
        }

        return m_Initialized ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
    }

    // Always clear the DMA destination first so underruns / early exits never
    // return stale WaveRT buffer contents.
    RtlZeroMemory(Buffer, BytesRequested);

    m_ReadPcmCallCount++;

    KIRQL oldIrql;
    KeAcquireSpinLock(&m_ContextLock, &oldIrql);

    const BOOLEAN connected =
        m_Context.Connected &&
        m_Context.Header != NULL &&
        m_Context.AudioData != NULL;

    if (!connected)
    {
        const ULONG64 callCount = m_ReadPcmCallCount;
        m_ReadPcmUnderrunCount++;
        const ULONG64 underrunCount = m_ReadPcmUnderrunCount;

        KeReleaseSpinLock(&m_ContextLock, oldIrql);

#if AUDIO_BRIDGE_KERNEL_DEBUG
        if (callCount == 1 || (callCount % 100) == 0)
        {
            DbgPrintEx(
                DPFLTR_DEFAULT_ID,
                DPFLTR_TRACE_LEVEL,
                "AudioBridgeKernel::ReadPcm() NOT CONNECTED "
                "callCount=%I64u bytesRequested=%lu underruns=%I64u\n",
                callCount,
                BytesRequested,
                underrunCount);
        }
#else
        UNREFERENCED_PARAMETER(callCount);
        UNREFERENCED_PARAMETER(underrunCount);
#endif

        return STATUS_SUCCESS;
    }

    PSHARED_AUDIO_HEADER header = m_Context.Header;
    PUCHAR               pcm    = m_Context.AudioData;
    const UINT32         bufSize = header->BufferSize;

    if (bufSize == 0)
    {
        m_ReadPcmUnderrunCount++;
        KeReleaseSpinLock(&m_ContextLock, oldIrql);
        return STATUS_SUCCESS;
    }

    const UINT32 writeIndex =
        ReadULongAcquire(reinterpret_cast<volatile ULONG*>(&header->WriteOffset));
    UINT32 readIndex = header->ReadOffset;

    const UINT32 availableBytes =
        AudioDataAvailable(writeIndex, readIndex, bufSize);
    const ULONG bytesToCopy = min(BytesRequested, availableBytes);

    if (bytesToCopy > 0)
    {
        const ULONG tailBytes = bufSize - readIndex;
        const ULONG firstSeg  = min(bytesToCopy, tailBytes);

        RtlCopyMemory(Buffer, pcm + readIndex, firstSeg);

        if (firstSeg < bytesToCopy)
        {
            RtlCopyMemory(
                reinterpret_cast<PUCHAR>(Buffer) + firstSeg,
                pcm,
                bytesToCopy - firstSeg);
        }

        readIndex = (readIndex + bytesToCopy) % bufSize;
        WriteULongRelease(
            reinterpret_cast<volatile ULONG*>(&header->ReadOffset),
            readIndex);

        m_ReadPcmBytesReadTotal += bytesToCopy;
    }

    const BOOLEAN underrun = (bytesToCopy < BytesRequested);
    if (underrun)
    {
        m_ReadPcmUnderrunCount++;
    }

    const ULONG64 callCount      = m_ReadPcmCallCount;
    const ULONG64 underrunCount  = m_ReadPcmUnderrunCount;
    const ULONG64 bytesReadTotal = m_ReadPcmBytesReadTotal;
    const UINT32  readOffsetAfter = readIndex;

    KeReleaseSpinLock(&m_ContextLock, oldIrql);

    // Remainder already zeroed before the copy.

    if (underrun &&
        (underrunCount == 1 || (underrunCount % 500) == 0))
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel::ReadPcm() UNDERRUN "
            "bytesRequested=%lu bytesRead=%lu availableBytes=%u "
            "underruns=%I64u\n",
            BytesRequested,
            bytesToCopy,
            availableBytes,
            underrunCount);
    }

#if AUDIO_BRIDGE_KERNEL_DEBUG
    if (callCount == 1 || (callCount % 100) == 0)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::ReadPcm() "
            "callCount=%I64u bytesRequested=%lu bytesRead=%lu "
            "availableBytes=%u ReadOffset=%u WriteOffset=%u "
            "underrun=%u underruns=%I64u bytesReadTotal=%I64u\n",
            callCount,
            BytesRequested,
            bytesToCopy,
            availableBytes,
            readOffsetAfter,
            writeIndex,
            underrun ? 1u : 0u,
            underrunCount,
            bytesReadTotal);
    }
#else
    UNREFERENCED_PARAMETER(callCount);
    UNREFERENCED_PARAMETER(bytesReadTotal);
    UNREFERENCED_PARAMETER(readOffsetAfter);
#endif

#if AUDIO_BRIDGE_PCM_VERIFY
    if (bytesToCopy >= (16 * sizeof(INT16)) &&
        (callCount % AUDIO_BRIDGE_PCM_VERIFY_INTERVAL) == 0)
    {
        const INT16* samples = reinterpret_cast<const INT16*>(Buffer);
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "PCM_VERIFY AudioBridgeKernel::ReadPcm packet=%I64u "
            "samples=[%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d]\n",
            callCount,
            (int)samples[0],  (int)samples[1],  (int)samples[2],  (int)samples[3],
            (int)samples[4],  (int)samples[5],  (int)samples[6],  (int)samples[7],
            (int)samples[8],  (int)samples[9],  (int)samples[10], (int)samples[11],
            (int)samples[12], (int)samples[13], (int)samples[14], (int)samples[15]);
    }
#endif

    if (callCount == 1 && bytesToCopy > 0)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_INFO_LEVEL,
            "AudioBridgeKernel::ReadPcm first packet after CONNECT "
            "bytesRead=%lu\n",
            bytesToCopy);
    }

    return STATUS_SUCCESS;
}
