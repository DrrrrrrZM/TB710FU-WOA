#pragma once
#include <ntddk.h>
#define WPP_INIT_TRACING(...) 0
#define WPP_CLEANUP(...)
#define WPP_CHECK_INIT 1
#define WPP_LEVEL_ENABLED(f) 0
#define WPP_LEVEL_LOGGER(f) 0
#define trace_verbose_enabled(f) 0
#define TraceEvents(level, flags, msg, ...) do { (void)(level); (void)(flags); } while (0)
#define TraceEventsWithGuid(...) do { } while (0)
#define TRACE_DRIVER 0
#define TRACE_DEVICE 0
#define TRACE_POWER 0
#define TRACE_RESOURCE 0
#define TRACE_RPMH 0
#define TRACE_CLOCK 0
#define TRACE_ACPI 0
#define TRACE_PPM 0
#define TRACE_IO 0
#ifndef TRACE_LEVEL_CRITICAL
#define TRACE_LEVEL_CRITICAL 1
#define TRACE_LEVEL_ERROR 2
#define TRACE_LEVEL_WARNING 3
#define TRACE_LEVEL_INFORMATION 4
#define TRACE_LEVEL_VERBOSE 5
#define TRACE_LEVEL_OFF 0
#endif
