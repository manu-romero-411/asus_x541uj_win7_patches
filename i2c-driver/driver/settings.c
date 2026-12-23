/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (C) 2026 Manuel Jesus Romero Mateos
 *
 * settings.c -- the knobs, in one table
 *
 * HKLM\SYSTEM\CurrentControlSet\Services\elan1200\Parameters, REG_DWORD. The
 * worker reads them again every two seconds, so a change applies on its own.
 * A value outside its range is ignored and the one in force stays.
 */

#include "elan1200.h"

typedef struct _ELAN_SETTING
{
    PCWSTR Name;
    ULONG  Offset;
    ULONG  Default;
    ULONG  Minimum;
    ULONG  Maximum;
} ELAN_SETTING;

#define SETTING(Name, Field, Default, Minimum, Maximum) \
    { Name, FIELD_OFFSET(ELAN1200_DEVICE, Field), Default, Minimum, Maximum }

/* The pad is 3200 units across, about 103 mm: 31 units are a millimetre. */
static const ELAN_SETTING g_Settings[] =
{
    SETTING(L"Sensitivity",   Sensitivity,     50,   5,  400),  /* percent */
    SETTING(L"NaturalScroll", NaturalScroll,    1,   0,    1),
    SETTING(L"Smooth",        Smooth,          10,   0,   90),  /* percent */
    SETTING(L"MaxStep",       MaxStep,        400,  20, 4000),
    SETTING(L"ButtonSlop",    ButtonSlop,      60,   0,  600),
    SETTING(L"PalmSize",      PalmSize,       110,   0,  300),  /* 0 = off */
    SETTING(L"PalmHoldMs",    PalmHoldMs,    1200,   0, 5000),
    SETTING(L"PalmBreak",     PalmBreak,      300,  40, 2000),
    SETTING(L"TopGuard",      TopGuard,        15,   0,   60),  /* percent */
    SETTING(L"RightZone",     RightZone,       50,  40,  100),  /* percent */
    SETTING(L"ButtonBand",    ButtonBand,      85,  50,  100),  /* percent */
    SETTING(L"TapHoldMs",     TapHoldMs,      150,   0,  400),
    SETTING(L"TapMinMs",      TapMinMs,        45,   0,  200),
    SETTING(L"TapMaxMs",      TapMaxMs,       320,  60, 1000),
    SETTING(L"TapMaxMove",    TapMaxMove,      55,   5,  300),
    SETTING(L"DoubleTapMs",   DoubleTapMs,    250, 100, 1500),
    SETTING(L"DoubleTapArea", DoubleTapArea,  155,  20, 2000),
    SETTING(L"DragWindowMs",  DragWindowMs,   450, 100, 1500),
    SETTING(L"DragStartMove", DragStartMove,  110,  10,  600),
    SETTING(L"Inertia",       InertiaOn,        1,   0,    1),
    SETTING(L"PairSpread",    PairSpread,      50,   5,  100),  /* percent */
};

static PULONG
ElanSettingField(
    PELAN1200_DEVICE Device,
    const ELAN_SETTING *Setting
    )
{
    return (PULONG)((PUCHAR)Device + Setting->Offset);
}

VOID
ElanDefaultSettings(
    PELAN1200_DEVICE Device
    )
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(g_Settings); i++)
    {
        *ElanSettingField(Device, &g_Settings[i]) = g_Settings[i].Default;
    }
}

VOID
ElanRefreshSettings(
    PELAN1200_DEVICE Device
    )
{
    RTL_QUERY_REGISTRY_TABLE table[2];
    ULONG value;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(g_Settings); i++)
    {
        const ELAN_SETTING *setting = &g_Settings[i];
        PULONG field = ElanSettingField(Device, setting);

        value = *field;
        RtlZeroMemory(table, sizeof(table));
        table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
        table[0].Name = (PWSTR)setting->Name;
        table[0].EntryContext = &value;
        table[0].DefaultType = REG_DWORD;
        table[0].DefaultData = field;
        table[0].DefaultLength = sizeof(ULONG);

        if (NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES,
                                              L"elan1200\\Parameters",
                                              table, NULL, NULL)) &&
            value != *field &&
            value >= setting->Minimum && value <= setting->Maximum)
        {
            DbgPrint("ELAN1200: %ws %lu -> %lu\n", setting->Name, *field, value);
            *field = value;
        }
    }
}
