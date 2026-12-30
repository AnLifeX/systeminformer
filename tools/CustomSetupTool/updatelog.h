/*
 * This file is part of System Informer.
 *
 * The update log is written by the updater and by setup, so it is compiled into both.
 */

#ifndef UPDATELOG_H
#define UPDATELOG_H

PPH_STRING UpdateLogGetFileName(
    VOID
    );

VOID UpdateLogWrite(
    _In_ PCWSTR Source,
    _In_ _Printf_format_string_ PCWSTR Format,
    ...
    );

VOID UpdateLogWriteStatus(
    _In_ PCWSTR Source,
    _In_ PCWSTR Step,
    _In_ NTSTATUS Status
    );

VOID UpdateLogOpen(
    _In_opt_ HWND WindowHandle
    );

#endif
