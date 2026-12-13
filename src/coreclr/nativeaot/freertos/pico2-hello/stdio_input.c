// stdin for newlib, and so for Console.ReadLine (the runtime's SystemNative_Read calls read()).
//
// Replaces the SDK's weak _read, which busy-waits until input arrives; that keeps the calling
// task running and starves every lower-priority task. This one polls the SDK's stdio and
// sleeps a FreeRTOS tick between polls.
//
// It also reports end of file when no host has the USB serial port open, so a read with
// nobody attached returns (Console.ReadLine gives null) instead of waiting forever. That
// means input over UART alone isn't seen; drop the stdio_usb_connected check for that.

#include <errno.h>

#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "FreeRTOS.h"
#include "task.h"

#define STDIN_HANDLE 0

int _read(int handle, char* buffer, int length)
{
    if (handle != STDIN_HANDLE)
    {
        errno = EBADF;
        return -1;
    }

    for (;;)
    {
        // Take whatever has arrived, up to length.
        int count = 0;
        int c;
        while (count < length && (c = getchar_timeout_us(0)) >= 0)
        {
            buffer[count++] = (char)c;
        }

        if (count > 0)
        {
            return count;
        }

        if (!stdio_usb_connected())
        {
            return 0;
        }

        vTaskDelay(1);
    }
}
