/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    AudioBridgeIoctl.h

Abstract:

    IOCTL definitions for the AudioBridge kernel control device.

    This header is designed to be included from both the kernel-mode driver
    (adapter.cpp) and the user-mode AudioBridgeService.  It uses only basic
    integer types and the CTL_CODE macro — no WDK-only types appear here.

    User-mode callers open the device as:
        CreateFile(L"\\\\.\\AudioBridgeControl", ...)

--*/

#ifndef _AUDIOBRIDGE_IOCTL_H_
#define _AUDIOBRIDGE_IOCTL_H_

//
// Vendor-defined device type.
// Values 0x0000–0x7FFF are reserved for Microsoft;
// 0x8000–0xFFFF are available for independent hardware vendors.
//
#define AUDIOBRIDGE_DEVICE_TYPE  0x8100

//
// IOCTL_AUDIOBRIDGE_CONNECT
//
// AudioBridgeService calls this once after creating the shared section.
// In Phase 2 the input buffer will carry the HANDLE to the section object.
// In this Phase 2 stub the handler only logs the call and returns success.
//
// Transfer type : METHOD_BUFFERED
// Required access: FILE_WRITE_ACCESS
//
#define IOCTL_AUDIOBRIDGE_CONNECT \
    CTL_CODE(AUDIOBRIDGE_DEVICE_TYPE, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)

//
// IOCTL_AUDIOBRIDGE_DISCONNECT
//
// AudioBridgeService calls this before it exits so the driver can release
// the shared-memory mapping cleanly.
//
// Transfer type : METHOD_BUFFERED
// Required access: FILE_WRITE_ACCESS
//
#define IOCTL_AUDIOBRIDGE_DISCONNECT \
    CTL_CODE(AUDIOBRIDGE_DEVICE_TYPE, 0x802, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#endif // _AUDIOBRIDGE_IOCTL_H_
