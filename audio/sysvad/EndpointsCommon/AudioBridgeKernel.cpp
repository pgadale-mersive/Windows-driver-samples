/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeKernel.cpp

Abstract:

    Kernel-mode abstraction layer for the AudioBridge PCM source.

    Phase 1: silence stub — ReadPcm() produces silence.
    Phase 4: ObReferenceObjectByHandle on the IOCTL-caller section handle;
             section mapping and PCM read remain deferred.

--*/

#include <sysvad.h>
#include "AudioBridgeKernel.h"
#include "AudioBridgeShared.h"

namespace
{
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
}

//=============================================================================
#pragma code_seg("PAGE")
AudioBridgeKernel::AudioBridgeKernel()
    : m_Initialized(FALSE),
      m_Format(NULL),
      m_Context()
{
    PAGED_CODE();

    m_Context.Connected                 = false;
    m_Context.ConnectVersion            = 0;
    m_Context.SharedSectionHandleValue  = 0;
    m_Context.SectionHandle             = nullptr;
    m_Context.SectionObject             = nullptr;
    m_Context.MappedView                = nullptr;
    m_Context.Header                    = nullptr;
    m_Context.AudioData                 = nullptr;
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
    m_Context.Connected                 = false;
    m_Context.ConnectVersion            = 0;
    m_Context.SharedSectionHandleValue  = 0;
    m_Context.SectionHandle             = nullptr;
    m_Context.SectionObject             = nullptr;
    m_Context.MappedView                = nullptr;
    m_Context.Header                    = nullptr;
    m_Context.AudioData                 = nullptr;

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
// References the user-mode section handle in the IOCTL-caller process via
// ObReferenceObjectByHandle.  The section is not mapped yet.
//
#pragma code_seg("PAGE")
NTSTATUS
AudioBridgeKernel::Connect(
    _In_ const AUDIOBRIDGE_CONNECT_DATA* ConnectData)
{
    PAGED_CODE();

    if (ConnectData == NULL)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() ConnectData is NULL");
        return STATUS_INVALID_PARAMETER;
    }

    if (ConnectData->Version != AUDIOBRIDGE_CONNECT_DATA_VERSION)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() unsupported Version = %u",
            ConnectData->Version);
        return STATUS_INVALID_PARAMETER;
    }

    if (ConnectData->SharedSectionHandleValue == 0)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() SharedSectionHandleValue is zero");
        return STATUS_INVALID_HANDLE;
    }

    //
    // Drop any prior connection before referencing a new section object.
    //
    if (m_Context.SectionObject != NULL || m_Context.Connected)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() releasing prior connection");
        Disconnect();
    }

    m_Context.ConnectVersion           = ConnectData->Version;
    m_Context.SharedSectionHandleValue = ConnectData->SharedSectionHandleValue;
    m_Context.SectionHandle            =
        reinterpret_cast<HANDLE>(ConnectData->SharedSectionHandleValue);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect()");

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "Version = %u",
        m_Context.ConnectVersion);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "Received handle = 0x%p",
        m_Context.SectionHandle);

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect() calling ObReferenceObjectByHandle (UserMode, SECTION_MAP_READ | SECTION_MAP_WRITE)");

    POBJECT_TYPE* sectionObjectType = GetMmSectionObjectType();
    if (sectionObjectType == NULL || *sectionObjectType == NULL)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Connect() MmSectionObjectType is unavailable");

        m_Context.ConnectVersion           = 0;
        m_Context.SharedSectionHandleValue = 0;
        m_Context.SectionHandle            = NULL;
        m_Context.SectionObject            = NULL;
        m_Context.Connected                = false;

        return STATUS_PROCEDURE_NOT_FOUND;
    }

    PVOID sectionObject = NULL;
    const NTSTATUS referenceStatus = ObReferenceObjectByHandle(
        m_Context.SectionHandle,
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

        m_Context.ConnectVersion           = 0;
        m_Context.SharedSectionHandleValue = 0;
        m_Context.SectionHandle            = NULL;
        m_Context.SectionObject            = NULL;
        m_Context.Connected                = false;

        return referenceStatus;
    }

    m_Context.SectionObject = sectionObject;
    m_Context.Connected     = true;

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Connect() ObReferenceObjectByHandle succeeded");

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "SectionObject = %p",
        m_Context.SectionObject);

    return STATUS_SUCCESS;
}

//=============================================================================
//
// Disconnect
//
// Releases the referenced section object.  Does not close the user-mode handle.
//
#pragma code_seg("PAGE")
VOID
AudioBridgeKernel::Disconnect()
{
    PAGED_CODE();

    if (m_Context.SectionObject != NULL)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Disconnect() releasing SectionObject = %p",
            m_Context.SectionObject);

        ObDereferenceObject(m_Context.SectionObject);
        m_Context.SectionObject = NULL;
    }
    else if (m_Context.Connected)
    {
        DbgPrintEx(
            DPFLTR_DEFAULT_ID,
            DPFLTR_TRACE_LEVEL,
            "AudioBridgeKernel::Disconnect() no SectionObject to release");
    }

    m_Context.Connected                = false;
    m_Context.ConnectVersion           = 0;
    m_Context.SharedSectionHandleValue = 0;
    m_Context.SectionHandle            = NULL;
    m_Context.MappedView               = NULL;
    m_Context.Header                   = NULL;
    m_Context.AudioData                = NULL;

    DbgPrintEx(
        DPFLTR_DEFAULT_ID,
        DPFLTR_TRACE_LEVEL,
        "AudioBridgeKernel::Disconnect() complete");
}

//=============================================================================
//
// ReadPcm
//
// Called from WriteBytes() at DISPATCH_LEVEL — must remain in non-paged pool.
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

    RtlZeroMemory(Buffer, BytesRequested);

    return STATUS_SUCCESS;
}
