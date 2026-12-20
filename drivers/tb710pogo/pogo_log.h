#ifndef POGO_LOG_H
#define POGO_LOG_H

#include <ntddk.h>

VOID PogoLogInitialize(VOID);
VOID PogoLogCleanup(VOID);
VOID PogoLogPrintf(_In_z_ _Printf_format_string_ PCSTR Format, ...);

#define POGO_LOG(fmt, ...) PogoLogPrintf("tb710pogo: " fmt, ##__VA_ARGS__)

#endif /* POGO_LOG_H */
