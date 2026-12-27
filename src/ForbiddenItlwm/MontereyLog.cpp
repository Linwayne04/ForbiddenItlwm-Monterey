// SPDX-License-Identifier: GPL-2.0-or-later
// Shared logging normally supplied by ItlIwx.cpp, excluded on 7265.
#include "ItlIwm.hpp"
bool itlLogOn;
// Away cap for full scans while associated, from itlwm_scanout (0 = default 120 TU).
uint32_t itlScanMaxOutTU;
bool itlLogStartup;
// Fixed slots, so writers on any thread only need an atomic index. IOLog from
// this kext does not reach the unified log, and XYLog is kprintf only.
static char itlLogLines[512][160];
static volatile uint32_t itlLogNext;
void itlLogRing(const char *fmt, ...)
{
    const uint32_t n = __sync_fetch_and_add(&itlLogNext, 1);
    char *line = itlLogLines[n % 512];
    uint64_t t;
    uint64_t ms;
    clock_get_uptime(&t);
    absolutetime_to_nanoseconds(t, &ms);
    ms /= 1000000;
    int off = snprintf(line, 160, "%u.%03u ", (unsigned)(ms / 1000), (unsigned)(ms % 1000));
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + off, 160 - off, fmt, ap);
    va_end(ap);
}
