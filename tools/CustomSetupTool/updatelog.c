/*
 * This file is part of System Informer.
 *
 * The update log is written by the updater and by setup, so it is compiled into both.
 */

#include <ph.h>
#include "updatelog.h"

#define UPDATE_LOG_MAXIMUM_SIZE (1024 * 1024)
#define UPDATE_LOG_TRIMMED_SIZE (512 * 1024)

/**
 * Gets the name of the log file. It isn't stored in the install directory, which can be read-only
 * and is deleted by the uninstaller.
 *
 * \return The file name, or NULL.
 */
PPH_STRING UpdateLogGetFileName(
    VOID
    )
{
    static CONST GUID localAppData = { 0xF1B32785, 0x6FBA, 0x4FCF, { 0x9D, 0x55, 0x7B, 0x8E, 0x7F, 0x15, 0x70, 0x91 } };
    static CONST PH_STRINGREF fileName = PH_STRINGREF_INIT(L"\\SystemInformer\\update.log");

    return PhGetKnownFolderPath(&localAppData, &fileName);
}

/**
 * Discards the oldest entries.
 *
 * \param FileHandle A handle to the log file.
 */
static VOID UpdateLogTrim(
    _In_ HANDLE FileHandle
    )
{
    static CONST UCHAR byteOrderMark[] = { 0xEF, 0xBB, 0xBF };
    LARGE_INTEGER offset;
    PUCHAR buffer;
    ULONG length = 0;
    ULONG start = 0;
    ULONG written;

    buffer = PhAllocate(UPDATE_LOG_TRIMMED_SIZE);
    offset.QuadPart = -(LONGLONG)UPDATE_LOG_TRIMMED_SIZE;

    if (SetFilePointerEx(FileHandle, offset, NULL, FILE_END) &&
        ReadFile(FileHandle, buffer, UPDATE_LOG_TRIMMED_SIZE, &length, NULL))
    {
        // Continue with the first complete line.
        while (start < length && buffer[start++] != '\n')
            NOTHING;

        offset.QuadPart = 0;

        if (SetFilePointerEx(FileHandle, offset, NULL, FILE_BEGIN) && SetEndOfFile(FileHandle))
        {
            WriteFile(FileHandle, byteOrderMark, sizeof(byteOrderMark), &written, NULL);
            WriteFile(FileHandle, buffer + start, length - start, &written, NULL);
        }
    }

    PhFree(buffer);
}

/**
 * Opens the log file.
 *
 * \return A handle to the end of the log file, or NULL.
 */
static HANDLE UpdateLogOpenFile(
    VOID
    )
{
    static CONST UCHAR byteOrderMark[] = { 0xEF, 0xBB, 0xBF };
    PPH_STRING fileName;
    HANDLE fileHandle;
    BY_HANDLE_FILE_INFORMATION information;
    LARGE_INTEGER offset;
    ULONG_PTR separator;
    ULONG written;

    if (!(fileName = UpdateLogGetFileName()))
        return NULL;

    if ((separator = PhFindLastCharInString(fileName, 0, OBJ_NAME_PATH_SEPARATOR)) != SIZE_MAX)
    {
        PPH_STRING directoryName = PhSubstring(fileName, 0, separator);

        CreateDirectory(directoryName->Buffer, NULL);
        PhDereferenceObject(directoryName);
    }

    fileHandle = CreateFile(
        fileName->Buffer,
        FILE_GENERIC_READ | FILE_GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        NULL
        );

    PhDereferenceObject(fileName);

    if (fileHandle == INVALID_HANDLE_VALUE)
        return NULL;

    // Setup is elevated and the directory is writable by the user: don't write through links.
    if (!GetFileInformationByHandle(fileHandle, &information) ||
        FlagOn(information.dwFileAttributes, FILE_ATTRIBUTE_REPARSE_POINT) ||
        information.nNumberOfLinks != 1)
    {
        CloseHandle(fileHandle);
        return NULL;
    }

    if (information.nFileSizeHigh == 0 && information.nFileSizeLow == 0)
        WriteFile(fileHandle, byteOrderMark, sizeof(byteOrderMark), &written, NULL);
    else if (information.nFileSizeHigh || information.nFileSizeLow > UPDATE_LOG_MAXIMUM_SIZE)
        UpdateLogTrim(fileHandle);

    offset.QuadPart = 0;
    SetFilePointerEx(fileHandle, offset, NULL, FILE_END);

    return fileHandle;
}

/**
 * Appends a line to the log file. Failures are ignored.
 *
 * \param Source The component that writes the line.
 * \param Format The format string.
 */
VOID UpdateLogWrite(
    _In_ PCWSTR Source,
    _In_ _Printf_format_string_ PCWSTR Format,
    ...
    )
{
    va_list arguments;
    SYSTEMTIME time;
    HANDLE fileHandle;
    PPH_STRING message;
    PPH_STRING line;
    PPH_BYTES bytes;
    ULONG written;

    if (!(fileHandle = UpdateLogOpenFile()))
        return;

    va_start(arguments, Format);
    message = PhFormatString_V(Format, arguments);
    va_end(arguments);

    GetLocalTime(&time);
    line = PhFormatString(
        L"%04hu-%02hu-%02hu %02hu:%02hu:%02hu.%03hu [%s] %s\r\n",
        time.wYear,
        time.wMonth,
        time.wDay,
        time.wHour,
        time.wMinute,
        time.wSecond,
        time.wMilliseconds,
        Source,
        PhGetStringOrEmpty(message)
        );

    if (bytes = PhConvertUtf16ToUtf8Ex(line->Buffer, line->Length))
    {
        WriteFile(fileHandle, bytes->Buffer, (ULONG)bytes->Length, &written, NULL);
        PhDereferenceObject(bytes);
    }

    PhDereferenceObject(line);
    PhClearReference(&message);
    CloseHandle(fileHandle);
}

/**
 * Appends the result of a step to the log file.
 *
 * \param Source The component that writes the line.
 * \param Step The step.
 * \param Status The result.
 */
VOID UpdateLogWriteStatus(
    _In_ PCWSTR Source,
    _In_ PCWSTR Step,
    _In_ NTSTATUS Status
    )
{
    PPH_STRING message;

    if (NT_SUCCESS(Status))
    {
        UpdateLogWrite(Source, L"%s: OK", Step);
        return;
    }

    message = PhGetStatusMessage(Status, 0);
    UpdateLogWrite(Source, L"%s: failed [0x%08lx] %s", Step, Status, PhGetStringOrEmpty(message));
    PhClearReference(&message);
}

/**
 * Opens the log file with the default application.
 *
 * \param WindowHandle The parent window.
 */
VOID UpdateLogOpen(
    _In_opt_ HWND WindowHandle
    )
{
    PPH_STRING fileName;
    PPH_STRING parameters;
    PPH_STRING explorerFileName;
    static CONST GUID windowsDirectory = { 0xF38BF404, 0x1D43, 0x42F2, { 0x93, 0x05, 0x67, 0xDE, 0x0B, 0x28, 0xFC, 0x23 } };
    static CONST PH_STRINGREF explorerName = PH_STRINGREF_INIT(L"\\explorer.exe");

    if (!(fileName = UpdateLogGetFileName()))
        return;

    // N.B. The running Explorer opens the file, so the application isn't elevated.
    if (explorerFileName = PhGetKnownFolderPath(&windowsDirectory, &explorerName))
    {
        parameters = PhConcatStrings(3, L"\"", fileName->Buffer, L"\"");
        PhShellExecuteEx(WindowHandle, explorerFileName->Buffer, parameters->Buffer, NULL, SW_SHOW, PH_SHELL_EXECUTE_DEFAULT, 0, NULL);
        PhDereferenceObject(parameters);
        PhDereferenceObject(explorerFileName);
    }

    PhDereferenceObject(fileName);
}
