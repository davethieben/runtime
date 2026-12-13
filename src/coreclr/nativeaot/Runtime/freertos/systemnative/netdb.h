// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Stand-in for <netdb.h>, which newlib doesn't have, for building System.Native's pal_errno.c
// on FreeRTOS. pal_error_common.h only uses gai_strerror, for getaddrinfo errors, and only
// when an EAI_* constant is defined; none are here, so this never runs.

#pragma once

static inline const char* gai_strerror(int error)
{
    (void)error;
    return "Unknown getaddrinfo error";
}
