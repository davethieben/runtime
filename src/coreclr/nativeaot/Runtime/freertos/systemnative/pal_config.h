// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Stand-in for System.Native's configure-generated pal_config.h, so the FreeRTOS runtime can
// build System.Native's pal_errno.c (see Runtime/CMakeLists.txt). Every HAVE_* check stays
// undefined, which reads as 0. In particular that picks the POSIX strerror_r, which is the
// one newlib declares for C.

#pragma once
