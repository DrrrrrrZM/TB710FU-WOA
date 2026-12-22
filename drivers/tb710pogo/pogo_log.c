/*
 * tb710pogo file logger.
 *
 * File output is best-effort and strictly PASSIVE_LEVEL only (ZwCreateFile/
 * ZwWriteFile may block).  DbgPrintEx is emitted from every IRQL so the
 * driver remains diagnosable when the file cannot be opened.  A KMUTEX is used
 * instead of a spinlock/fast mutex so the IRQL stays at PASSIVE while writing.
 */
#include "pogo_log.h"
#include <ntstrsafe.h>
#include <stdarg.h>

#define POGO_LOG_PATH L"\\??\\C:\\Windows\\tb710pogo.log"
#define POGO_LOG_LINE 768

static KMUTEX g_LogMutex;
static BOOLEAN g_LogMutexReady;
static BOOLEAN g_LogOpenAttempted;
static HANDLE g_LogFile;
static LARGE_INTEGER g_LogFrequency;
static volatile LONG g_LogLines;
static volatile LONG g_LogFileFailures;

static SIZE_T PogoLogLength(_In_z_ const char *Text)
{
    SIZE_T n = 0;
    while (Text[n] != 0) {
        n++;
    }
    return n;
}

VOID PogoLogInitialize(VOID)
{
    if (g_LogMutexReady) {
        return;
    }
    KeInitializeMutex(&g_LogMutex, 0);
    g_LogFrequency = KeQueryPerformanceCounter(NULL);
    if (g_LogFrequency.QuadPart == 0) {
        g_LogFrequency.QuadPart = 1;
    }
    g_LogMutexReady = TRUE;
}

static VOID PogoLogOpenFile(VOID)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;

    if (g_LogOpenAttempted) {
        return;
    }
    g_LogOpenAttempted = TRUE;

    RtlInitUnicodeString(&path, POGO_LOG_PATH);
    InitializeObjectAttributes(&oa, &path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    RtlZeroMemory(&iosb, sizeof(iosb));
    st = ZwCreateFile(&g_LogFile,
                      FILE_APPEND_DATA | SYNCHRONIZE,
                      &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN_IF,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                      NULL, 0);
    if (!NT_SUCCESS(st)) {
        g_LogFile = NULL;
        InterlockedIncrement(&g_LogFileFailures);
    }
}

VOID PogoLogPrintf(_In_z_ _Printf_format_string_ PCSTR Format, ...)
{
    char line[POGO_LOG_LINE];
    char body[512];
    va_list args;
    LARGE_INTEGER now;
    ULONGLONG ticks;
    ULONG seconds, millis;
    SIZE_T n;

    if (!g_LogMutexReady) {
        PogoLogInitialize();
    }

    body[0] = 0;
    va_start(args, Format);
    (VOID)RtlStringCbVPrintfA(body, sizeof(body), Format, args);
    va_end(args);

    n = PogoLogLength(body);
    while (n > 0 && (body[n - 1] == '\n' || body[n - 1] == '\r')) {
        body[--n] = 0;
    }

    now = KeQueryPerformanceCounter(NULL);
    ticks = (ULONGLONG)now.QuadPart;
    seconds = (ULONG)(ticks / (ULONGLONG)g_LogFrequency.QuadPart);
    millis = (ULONG)(((ticks % (ULONGLONG)g_LogFrequency.QuadPart) * 1000ULL) /
                     (ULONGLONG)g_LogFrequency.QuadPart);
    line[0] = 0;
    (VOID)RtlStringCbPrintfA(line, sizeof(line), "[%u.%03u] %s\r\n",
                             seconds, millis, body);
    InterlockedIncrement(&g_LogLines);

    DbgPrintEx(77, 0, "%s", line);

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }

    KeWaitForSingleObject(&g_LogMutex, Executive, KernelMode, FALSE, NULL);
    PogoLogOpenFile();
    if (g_LogFile != NULL) {
        IO_STATUS_BLOCK iosb;
        NTSTATUS st;
        RtlZeroMemory(&iosb, sizeof(iosb));
        st = ZwWriteFile(g_LogFile, NULL, NULL, NULL, &iosb,
                         line, (ULONG)PogoLogLength(line), NULL, NULL);
        if (!NT_SUCCESS(st)) {
            InterlockedIncrement(&g_LogFileFailures);
            (VOID)ZwClose(g_LogFile);
            g_LogFile = NULL;
        }
    }
    KeReleaseMutex(&g_LogMutex, FALSE);
}

VOID PogoLogCleanup(VOID)
{
    if (!g_LogMutexReady) {
        return;
    }
    KeWaitForSingleObject(&g_LogMutex, Executive, KernelMode, FALSE, NULL);
    if (g_LogFile != NULL) {
        (VOID)ZwClose(g_LogFile);
        g_LogFile = NULL;
    }
    KeReleaseMutex(&g_LogMutex, FALSE);
}
