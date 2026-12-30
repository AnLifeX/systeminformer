/*
 * Copyright (c) 2022 Winsider Seminars & Solutions, Inc.  All rights reserved.
 *
 * This file is part of System Informer.
 *
 * Authors:
 *
 *     dmex
 *
 */

#include "setup.h"

// Marks files that are in use and were renamed inside the install directory.
#define SETUP_ASIDE_EXTENSION L".si-old"

/**
 * The files installed by setup, including the files of previous versions.
 *
 * N.B. This list is only used when the install directory also contains files that were not
 * installed by setup, in which case the directory can't be deleted as a whole.
 */
static CONST PCWSTR SetupInstalledFiles[] =
{
    L"CHANGELOG.txt",
    L"COPYRIGHT.txt",
    L"LICENSE.txt",
    L"README.txt",
    L"ksi.dll",
    L"ksi.dll-old",
    L"ksi.pdb",
    L"ksidyn.bin",
    L"ksidyn.sig",
    L"peview.exe",
    L"peview.pdb",
    L"peview.sig",
    L"simcp.exe",
    L"simcp.pdb",
    L"SystemInformer.exe",
    L"SystemInformer.pdb",
    L"SystemInformer.sig",
    L"SystemInformer.sys",
    L"systeminformer-setup.exe",
    L"update.lock",
    L"plugins\\AgentTools.dll",
    L"plugins\\DotNetTools.dll",
    L"plugins\\DotNetTools.sig",
    L"plugins\\ExtendedNotifications.dll",
    L"plugins\\ExtendedServices.dll",
    L"plugins\\ExtendedTools.dll",
    L"plugins\\ExtendedTools.sig",
    L"plugins\\HardwareDevices.dll",
    L"plugins\\NetworkTools.dll",
    L"plugins\\OnlineChecks.dll",
    L"plugins\\ToolStatus.dll",
    L"plugins\\Updater.dll",
    L"plugins\\UserNotes.dll",
    L"plugins\\WindowExplorer.dll",
    L"Resources\\CapsList.txt",
    L"Resources\\EtwGuids.txt",
    L"Resources\\icon.png",
    L"Resources\\PoolTag.txt",
    L"Resources\\settings.schema.json",
    L"x86\\SystemInformer.exe",
    L"x86\\plugins\\DotNetTools.dll",
    L"x86\\plugins\\ExtendedTools.dll",
};

/**
 * The directories created by setup. Children are listed before their parent.
 */
static CONST PCWSTR SetupInstalledDirectories[] =
{
    L"x86\\plugins",
    L"x86",
    L"plugins",
    L"Resources",
};

/**
 * Moves a file that is in use out of the way so that its directory and name can be reused, and
 * removes it at the next reboot.
 *
 * The file is moved into the temporary directory. When that is on another volume the file is
 * renamed instead: scheduling the original name for deletion would remove the new file when
 * System Informer is installed again before the reboot.
 *
 * \param FileName The file name.
 * \return TRUE if the file left its directory, otherwise FALSE.
 */
BOOLEAN SetupMoveFileAside(
    _In_ PPH_STRING FileName
    )
{
    PPH_STRING newFileName;
    WCHAR randomString[9] = L"";

    newFileName = PhGetTemporaryDirectoryRandomAlphaFileName();

    // N.B. PhMoveFileWin32 copies the file and keeps the original when the volumes differ.
    if (newFileName && MoveFileEx(PhGetString(FileName), PhGetString(newFileName), MOVEFILE_REPLACE_EXISTING))
    {
        UpdateLogWrite(L"Setup", L"In use, moved to %s: %s", PhGetString(newFileName), PhGetString(FileName));
        MoveFileEx(PhGetString(newFileName), NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
        PhDereferenceObject(newFileName);
        return TRUE;
    }

    PhClearReference(&newFileName);

    UpdateLogWrite(L"Setup", L"In use, deleted at the next restart: %s", PhGetString(FileName));

    PhGenerateRandomAlphaString(randomString, RTL_NUMBER_OF(randomString));
    newFileName = PhConcatStrings(4, PhGetString(FileName), L".", randomString, SETUP_ASIDE_EXTENSION);

    if (MoveFileEx(PhGetString(FileName), PhGetString(newFileName), 0))
        MoveFileEx(PhGetString(newFileName), NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    else
        MoveFileEx(PhGetString(FileName), NULL, MOVEFILE_DELAY_UNTIL_REBOOT);

    PhDereferenceObject(newFileName);

    return FALSE;
}

/**
 * Deletes the files installed by setup and leaves everything else alone.
 *
 * \param Context The setup context.
 * \param Prefix The install directory with a trailing separator.
 */
static VOID SetupDeleteInstalledFiles(
    _Inout_ PPH_SETUP_CONTEXT Context,
    _In_ PPH_STRING Prefix
    )
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(SetupInstalledFiles); i++)
    {
        PPH_STRING fileName = PhConcatStringRefZ(&Prefix->sr, SetupInstalledFiles[i]);

        if (PhDoesFileExistWin32(PhGetString(fileName)) && !NT_SUCCESS(PhDeleteFileWin32(PhGetString(fileName))))
        {
            if (!SetupMoveFileAside(fileName))
                Context->NeedsReboot = TRUE;
        }

        PhDereferenceObject(fileName);
    }

    for (ULONG i = 0; i < RTL_NUMBER_OF(SetupInstalledDirectories); i++)
    {
        PPH_STRING directoryName = PhConcatStringRefZ(&Prefix->sr, SetupInstalledDirectories[i]);

        // Only removes empty directories.
        RemoveDirectory(PhGetString(directoryName));
        PhDereferenceObject(directoryName);
    }
}

/**
 * Deletes the files that previous versions of setup extracted next to the install directory.
 *
 * Setup used to append the file names to the selected directory without a separator, for example
 * "D:\Apps\Folderplugins\Updater.dll" instead of "D:\Apps\Folder\plugins\Updater.dll".
 *
 * \param Context The setup context.
 */
VOID SetupDeleteMisplacedFiles(
    _Inout_ PPH_SETUP_CONTEXT Context
    )
{
    PH_STRINGREF installPath = Context->SetupInstallPath->sr;
    PPH_STRING prefix;
    PPH_STRING applicationFileName;

    while (PhEndsWithStringRef(&installPath, &PhNtPathSeparatorString, FALSE))
        installPath.Length -= sizeof(WCHAR);

    // Volume root.
    if (installPath.Length <= 2 * sizeof(WCHAR))
        return;

    prefix = PhCreateString2(&installPath);
    applicationFileName = PhConcatStringRefZ(&prefix->sr, L"SystemInformer.exe");

    if (PhDoesFileExistWin32(PhGetString(applicationFileName)))
    {
        UpdateLogWrite(L"Setup", L"Deleting misplaced files of a previous version: %s*", PhGetString(prefix));
        SetupDeleteInstalledFiles(Context, prefix);
    }

    PhDereferenceObject(applicationFileName);
    PhDereferenceObject(prefix);
}

/**
 * Determines whether a file in the root of the install directory was created by setup or by
 * System Informer.
 *
 * \param FileName The file name without a path.
 * \return TRUE if the file belongs to System Informer, otherwise FALSE.
 */
BOOLEAN SetupIsInstalledFileName(
    _In_ PCPH_STRINGREF FileName
    )
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(SetupInstalledFiles); i++)
    {
        PH_STRINGREF installedName;
        PH_STRINGREF remaining;

        PhInitializeStringRefLongHint(&installedName, SetupInstalledFiles[i]);

        if (!PhStartsWithStringRef(FileName, &installedName, TRUE))
            continue;

        // Includes "SystemInformer.exe.settings.json" and "file.<session>.bak".
        remaining = *FileName;
        PhSkipStringRef(&remaining, installedName.Length);

        if (remaining.Length == 0 || remaining.Buffer[0] == L'.')
            return TRUE;
    }

    return FALSE;
}

/**
 * Callback that stops at the first directory entry that was not created by setup or by
 * System Informer.
 */
_Function_class_(PH_ENUM_DIRECTORY_FILE)
static BOOLEAN SetupIsDedicatedDirectoryCallback(
    _In_ HANDLE RootDirectory,
    _In_ PFILE_DIRECTORY_INFORMATION Information,
    _In_ PVOID Context
    )
{
    PH_STRINGREF fileName;

    fileName.Buffer = Information->FileName;
    fileName.Length = Information->FileNameLength;

    if (PATH_IS_WIN32_RELATIVE_PREFIX(&fileName))
        return TRUE;

    if (FlagOn(Information->FileAttributes, FILE_ATTRIBUTE_DIRECTORY))
    {
        for (ULONG i = 0; i < RTL_NUMBER_OF(SetupInstalledDirectories); i++)
        {
            if (PhEqualStringRef2(&fileName, SetupInstalledDirectories[i], TRUE))
                return TRUE;
        }

        // Staging directory of an interrupted update.
        if (PhStartsWithStringRef2(&fileName, L"update.", TRUE) && PhEndsWithStringRef2(&fileName, L".staging", TRUE))
            return TRUE;
    }
    else
    {
        if (SetupIsInstalledFileName(&fileName))
            return TRUE;
    }

    *(PBOOLEAN)Context = FALSE;
    return FALSE;
}

/**
 * Determines whether a directory only contains System Informer.
 *
 * \param DirectoryPath The directory path.
 * \return TRUE if the directory can be deleted as a whole, otherwise FALSE.
 */
BOOLEAN SetupIsDedicatedDirectory(
    _In_ PPH_STRING DirectoryPath
    )
{
    HANDLE directoryHandle;
    BOOLEAN dedicated = TRUE;

    if (!NT_SUCCESS(PhCreateFileWin32(
        &directoryHandle,
        PhGetString(DirectoryPath),
        FILE_LIST_DIRECTORY | SYNCHRONIZE,
        FILE_ATTRIBUTE_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        FILE_OPEN,
        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT
        )))
    {
        return FALSE;
    }

    if (!NT_SUCCESS(PhEnumDirectoryFile(directoryHandle, NULL, SetupIsDedicatedDirectoryCallback, &dedicated)))
        dedicated = FALSE;

    NtClose(directoryHandle);

    return dedicated;
}

/**
 * Determines whether a directory contains an installation, including one that was only partially removed.
 *
 * \param DirectoryPath The directory path.
 * \return TRUE if the directory contains an installation, otherwise FALSE.
 */
BOOLEAN SetupDirectoryContainsInstall(
    _In_ PPH_STRING DirectoryPath
    )
{
    static CONST PCWSTR fileNames[] =
    {
        L"\\SystemInformer.exe",
        L"\\SystemInformer.sys",
        L"\\ksidyn.bin",
        L"\\ksi.dll-old",
        L"SystemInformer.exe", // see SetupDeleteMisplacedFiles
    };
    BOOLEAN result = FALSE;
    PH_STRINGREF directoryName = DirectoryPath->sr;

    while (PhEndsWithStringRef(&directoryName, &PhNtPathSeparatorString, FALSE))
        directoryName.Length -= sizeof(WCHAR);

    for (ULONG i = 0; i < RTL_NUMBER_OF(fileNames) && !result; i++)
    {
        PPH_STRING fileName = PhConcatStringRefZ(&directoryName, fileNames[i]);

        result = PhDoesFileExistWin32(PhGetString(fileName));
        PhDereferenceObject(fileName);
    }

    return result;
}

/**
 * Determines the directory to uninstall.
 *
 * The uninstall registration can be missing or belong to another installation, so the uninstaller
 * inside an install directory always removes that directory.
 *
 * \param Context The setup context.
 */
VOID SetupInitializeUninstallPath(
    _Inout_ PPH_SETUP_CONTEXT Context
    )
{
    static CONST PH_STRINGREF uninstallFileName = PH_STRINGREF_INIT(L"systeminformer-setup.exe");
    PPH_STRING registeredPath = GetApplicationInstallPath();
    PPH_STRING applicationFileName = PhGetApplicationFileNameWin32();
    PPH_STRING applicationDirectory = NULL;
    PH_STRINGREF directoryPart;
    PH_STRINGREF namePart;

    if (applicationFileName &&
        PhSplitStringRefAtLastChar(&applicationFileName->sr, OBJ_NAME_PATH_SEPARATOR, &directoryPart, &namePart) &&
        PhEqualStringRef(&namePart, &uninstallFileName, TRUE))
    {
        applicationDirectory = PhCreateString2(&directoryPart);

        if (!SetupDirectoryContainsInstall(applicationDirectory))
            PhClearReference(&applicationDirectory);
    }

    if (applicationDirectory)
    {
        BOOLEAN registered = FALSE;

        if (!PhIsNullOrEmptyString(registeredPath))
        {
            PPH_STRING registeredTarget = SetupResolveInstallPath(registeredPath);
            PPH_STRING applicationTarget = SetupResolveInstallPath(applicationDirectory);

            // The registered path can be a link to this directory (e.g. Scoop). Keep it so the link is removed too.
            if (registeredTarget && applicationTarget)
                registered = PhEqualString(registeredTarget, applicationTarget, TRUE);

            if (!registered && SetupDirectoryContainsInstall(registeredPath))
                Context->SetupUninstallFilesOnly = TRUE;

            PhClearReference(&registeredTarget);
            PhClearReference(&applicationTarget);
        }

        if (!registered)
            PhSetReference(&Context->SetupInstallPath, applicationDirectory);

        PhDereferenceObject(applicationDirectory);
    }
    else if (PhIsNullOrEmptyString(registeredPath) && !SetupDirectoryContainsInstall(Context->SetupInstallPath))
    {
        Context->SetupNotFound = TRUE;
    }

    PhClearReference(&applicationFileName);
    PhClearReference(&registeredPath);
}

/**
 * Callback for scheduling directory entries for deletion at the next reboot.
 *
 * \param RootDirectory Handle to the parent directory.
 * \param Information Pointer to a FILE_DIRECTORY_INFORMATION structure for the current entry.
 * \param Context The parent directory path (with a trailing separator).
 * \return TRUE to continue enumeration, FALSE to stop.
 */
_Function_class_(PH_ENUM_DIRECTORY_FILE)
static BOOLEAN SetupDeleteDirectoryOnRebootCallback(
    _In_ HANDLE RootDirectory,
    _In_ PFILE_DIRECTORY_INFORMATION Information,
    _In_ PVOID Context
    )
{
    PPH_STRING parentPath = Context;
    PH_STRINGREF fileName;
    PPH_STRING fullPath;

    fileName.Buffer = Information->FileName;
    fileName.Length = Information->FileNameLength;

    if (PATH_IS_WIN32_RELATIVE_PREFIX(&fileName))
        return TRUE;

    fullPath = PhConcatStringRef2(&parentPath->sr, &fileName);

    if (FlagOn(Information->FileAttributes, FILE_ATTRIBUTE_DIRECTORY))
    {
        // Skip reparse points so we never walk outside the install directory.
        if (!FlagOn(Information->FileAttributes, FILE_ATTRIBUTE_REPARSE_POINT))
        {
            HANDLE directoryHandle;
            PPH_STRING childPath;

            childPath = PhConcatStringRef2(&fullPath->sr, &PhNtPathSeparatorString);

            if (NT_SUCCESS(PhCreateFileWin32(
                &directoryHandle,
                PhGetString(fullPath),
                FILE_LIST_DIRECTORY | SYNCHRONIZE,
                FILE_ATTRIBUTE_DIRECTORY,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                FILE_OPEN,
                FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT
                )))
            {
                PhEnumDirectoryFile(directoryHandle, NULL, SetupDeleteDirectoryOnRebootCallback, childPath);
                NtClose(directoryHandle);
            }

            PhDereferenceObject(childPath);
        }
    }

    // Deletes are processed in registration order: children are registered before their parent.
    MoveFileEx(PhGetString(fullPath), NULL, MOVEFILE_DELAY_UNTIL_REBOOT);

    PhDereferenceObject(fullPath);

    return TRUE;
}

/**
 * Callback for moving files out of a directory into the temporary directory.
 * Files that are in use can't be deleted but can usually be renamed.
 *
 * \param RootDirectory Handle to the parent directory.
 * \param Information Pointer to a FILE_DIRECTORY_INFORMATION structure for the current entry.
 * \param Context The parent directory path (with a trailing separator).
 * \return TRUE to continue enumeration, FALSE to stop.
 */
_Function_class_(PH_ENUM_DIRECTORY_FILE)
static BOOLEAN SetupMoveDirectoryToTempCallback(
    _In_ HANDLE RootDirectory,
    _In_ PFILE_DIRECTORY_INFORMATION Information,
    _In_ PVOID Context
    )
{
    PPH_STRING parentPath = Context;
    PH_STRINGREF fileName;
    PPH_STRING fullPath;

    fileName.Buffer = Information->FileName;
    fileName.Length = Information->FileNameLength;

    if (PATH_IS_WIN32_RELATIVE_PREFIX(&fileName))
        return TRUE;

    fullPath = PhConcatStringRef2(&parentPath->sr, &fileName);

    if (FlagOn(Information->FileAttributes, FILE_ATTRIBUTE_DIRECTORY))
    {
        if (!FlagOn(Information->FileAttributes, FILE_ATTRIBUTE_REPARSE_POINT))
        {
            HANDLE directoryHandle;
            PPH_STRING childPath;

            childPath = PhConcatStringRef2(&fullPath->sr, &PhNtPathSeparatorString);

            if (NT_SUCCESS(PhCreateFileWin32(
                &directoryHandle,
                PhGetString(fullPath),
                FILE_LIST_DIRECTORY | SYNCHRONIZE,
                FILE_ATTRIBUTE_DIRECTORY,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                FILE_OPEN,
                FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT
                )))
            {
                PhEnumDirectoryFile(directoryHandle, NULL, SetupMoveDirectoryToTempCallback, childPath);
                NtClose(directoryHandle);
            }

            PhDereferenceObject(childPath);
        }
    }
    else if (!NT_SUCCESS(PhDeleteFileWin32(PhGetString(fullPath))) &&
        !PhEndsWithStringRef2(&fileName, SETUP_ASIDE_EXTENSION, TRUE)) // already renamed
    {
        SetupMoveFileAside(fullPath);
    }

    PhDereferenceObject(fullPath);

    return TRUE;
}

/**
 * Moves all files in a directory tree to the temporary directory.
 *
 * \param DirectoryPath The directory path.
 */
VOID SetupMoveDirectoryToTemp(
    _In_ PPH_STRING DirectoryPath
    )
{
    HANDLE directoryHandle;
    PPH_STRING rootPath;

    if (PhEndsWithStringRef(&DirectoryPath->sr, &PhNtPathSeparatorString, FALSE))
        rootPath = PhReferenceObject(DirectoryPath);
    else
        rootPath = PhConcatStringRef2(&DirectoryPath->sr, &PhNtPathSeparatorString);

    // Don't follow the root if it's a junction/symlink (e.g. Scoop's "current" link),
    // matching PhDeleteDirectoryWin32 which only removes the link itself.
    if (NT_SUCCESS(PhCreateFileWin32(
        &directoryHandle,
        PhGetString(rootPath),
        FILE_LIST_DIRECTORY | SYNCHRONIZE,
        FILE_ATTRIBUTE_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        FILE_OPEN,
        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT
        )))
    {
        PhEnumDirectoryFile(directoryHandle, NULL, SetupMoveDirectoryToTempCallback, rootPath);
        NtClose(directoryHandle);
    }

    PhDereferenceObject(rootPath);
}

/**
 * Schedules a directory tree for deletion at the next reboot.
 *
 * \param DirectoryPath The directory path.
 */
VOID SetupDeleteDirectoryOnReboot(
    _In_ PPH_STRING DirectoryPath
    )
{
    HANDLE directoryHandle;
    PPH_STRING rootPath;

    if (PhEndsWithStringRef(&DirectoryPath->sr, &PhNtPathSeparatorString, FALSE))
        rootPath = PhReferenceObject(DirectoryPath);
    else
        rootPath = PhConcatStringRef2(&DirectoryPath->sr, &PhNtPathSeparatorString);

    if (NT_SUCCESS(PhCreateFileWin32(
        &directoryHandle,
        PhGetString(rootPath),
        FILE_LIST_DIRECTORY | SYNCHRONIZE,
        FILE_ATTRIBUTE_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        FILE_OPEN,
        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT
        )))
    {
        PhEnumDirectoryFile(directoryHandle, NULL, SetupDeleteDirectoryOnRebootCallback, rootPath);
        NtClose(directoryHandle);
    }

    // The root directory goes last, after everything inside it.
    MoveFileEx(PhGetString(DirectoryPath), NULL, MOVEFILE_DELAY_UNTIL_REBOOT);

    PhDereferenceObject(rootPath);
}

/**
 * Resolves the install directory through any junctions or symbolic links
 * (e.g. Scoop's "current" link) to the real directory on disk.
 *
 * \param DirectoryPath The install directory path.
 * \return The resolved directory path, or NULL if it couldn't be resolved or
 * resolves to a volume root.
 */
PPH_STRING SetupResolveInstallPath(
    _In_ PPH_STRING DirectoryPath
    )
{
    static CONST PH_STRINGREF win32PrefixSr = PH_STRINGREF_INIT(L"\\\\?\\");
    static CONST PH_STRINGREF uncPrefixSr = PH_STRINGREF_INIT(L"\\\\?\\UNC\\");
    HANDLE directoryHandle;
    PPH_STRING finalPath = NULL;
    ULONG length;

    // Open without FILE_OPEN_REPARSE_POINT so any links are followed to the target.
    if (!NT_SUCCESS(PhCreateFileWin32(
        &directoryHandle,
        PhGetString(DirectoryPath),
        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_ATTRIBUTE_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        FILE_OPEN,
        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT
        )))
    {
        return NULL;
    }

    length = GetFinalPathNameByHandle(directoryHandle, NULL, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);

    if (length)
    {
        finalPath = PhCreateStringEx(NULL, length * sizeof(WCHAR));

        length = GetFinalPathNameByHandle(directoryHandle, finalPath->Buffer, length, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);

        if (length && length * sizeof(WCHAR) < finalPath->Length)
        {
            finalPath->Length = length * sizeof(WCHAR);
            finalPath->Buffer[length] = UNICODE_NULL;
        }
        else
        {
            PhClearReference(&finalPath);
        }
    }

    NtClose(directoryHandle);

    if (!finalPath)
        return NULL;

    // Strip the \\?\ prefix for local paths (keep \\?\UNC\ as-is).
    if (PhStartsWithStringRef(&finalPath->sr, &win32PrefixSr, FALSE) &&
        !PhStartsWithStringRef(&finalPath->sr, &uncPrefixSr, TRUE))
    {
        PhMoveReference(&finalPath, PhCreateStringEx(
            finalPath->Buffer + win32PrefixSr.Length / sizeof(WCHAR),
            finalPath->Length - win32PrefixSr.Length
            ));
    }

    if (PhEndsWithStringRef(&finalPath->sr, &PhNtPathSeparatorString, FALSE))
    {
        finalPath->Length -= sizeof(WCHAR);
        finalPath->Buffer[finalPath->Length / sizeof(WCHAR)] = UNICODE_NULL;
    }

    // Never delete a volume root (e.g. a link that points at C:\).
    if (finalPath->Length <= 2 * sizeof(WCHAR))
    {
        PhDereferenceObject(finalPath);
        return NULL;
    }

    return finalPath;
}

/**
 * Removes a directory tree, falling back to the temporary directory and
 * delete-on-reboot for files that are in use.
 *
 * \param Context The setup context.
 * \param DirectoryPath The directory path.
 */
static VOID SetupRemoveInstallDirectory(
    _In_ PPH_SETUP_CONTEXT Context,
    _In_ PPH_STRING DirectoryPath
    )
{
    PH_STRINGREF directoryName = DirectoryPath->sr;
    PPH_STRING directoryPath;
    PPH_STRING directoryRoot;
    ULONG attributes;
    BOOLEAN dedicated;

    // N.B. A trailing separator resolves links.
    while (PhEndsWithStringRef(&directoryName, &PhNtPathSeparatorString, FALSE))
        directoryName.Length -= sizeof(WCHAR);

    directoryPath = PhCreateString2(&directoryName);
    attributes = GetFileAttributes(PhGetString(directoryPath));

    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        PhDereferenceObject(directoryPath);
        return;
    }

    if (FlagOn(attributes, FILE_ATTRIBUTE_REPARSE_POINT))
    {
        PhDereferenceObject(directoryPath);

        // Keep the link when the directory it points to was kept.
        if (Context->SetupKeptFiles)
            return;
    }
    else
    {
        directoryRoot = PhConcatStringRef2(&directoryPath->sr, &PhNtPathSeparatorString);
        dedicated = directoryPath->Length > 2 * sizeof(WCHAR) && SetupIsDedicatedDirectory(directoryRoot);

        if (!dedicated)
        {
            // The directory contains other files: only delete the files installed by setup.
            UpdateLogWrite(L"Setup", L"Directory contains other files, only deleting installed files: %s", PhGetString(directoryPath));
            SetupDeleteInstalledFiles(Context, directoryRoot);
            Context->SetupKeptFiles = directoryPath->Length <= 2 * sizeof(WCHAR) || !RemoveDirectory(PhGetString(directoryPath));
        }

        PhDereferenceObject(directoryRoot);
        PhDereferenceObject(directoryPath);

        if (!dedicated)
            return;
    }

    if (!NT_SUCCESS(PhDeleteDirectoryWin32(&DirectoryPath->sr)))
    {
        //
        // Files that are still in use (e.g. ksi.dll) can't be deleted but can be renamed.
        // Move everything to the temporary directory and retry removing the directory.
        // If that also fails, schedule the remainder for deletion at the next reboot.
        // See SetupUninstallBuild for the full sequence.
        //

        SetupMoveDirectoryToTemp(DirectoryPath);

        if (!NT_SUCCESS(PhDeleteDirectoryWin32(&DirectoryPath->sr)))
        {
            // Anything that couldn't be moved (e.g. the temp directory is on another volume)
            // is removed at the next reboot, followed by the directory itself.
            SetupDeleteDirectoryOnReboot(DirectoryPath);

            Context->NeedsReboot = TRUE;
        }
    }
}

/**
 * Uninstalls System Informer.
 *
 * If the install directory is a junction or symbolic link (e.g. Scoop's
 * "current" link), the real target directory is removed first and then the
 * link itself.
 *
 * Only the files installed by setup are deleted when the install directory also
 * contains other files (see SetupIsDedicatedDirectory).
 *
 * Otherwise the install directory is removed with PhDeleteDirectoryWin32. If that fails:
 * 1. SetupMoveDirectoryToTemp renames every file in the install tree into the
 *    temporary directory under a random name (reparse points are skipped). Files
 *    that are in use can usually be renamed even when they can't be deleted.
 *    They are renamed in place when the temporary directory is on another volume.
 * 2. PhDeleteDirectoryWin32 is retried, which normally succeeds after the move.
 * 3. Each moved file is also scheduled for deletion at the next reboot in case
 *    a locked handle keeps it alive.
 * 4. If the retry still fails (e.g. the temporary directory is on another
 *    volume), SetupDeleteDirectoryOnReboot schedules the remaining files and
 *    directories (children first, root last) for deletion at the next reboot
 *    and NeedsReboot is set.
 *
 * \param Context The setup context.
 * \return Successful or errant status.
 */
_Function_class_(USER_THREAD_START_ROUTINE)
NTSTATUS CALLBACK SetupUninstallBuild(
    _In_ PPH_SETUP_CONTEXT Context
    )
{
    NTSTATUS status;

    Context->LastStatus = STATUS_SUCCESS; // clear any error from a previous attempt (Retry)

    UpdateLogWrite(
        L"Setup",
        L"Uninstall directory: %s, other installation registered %lu",
        PhGetString(Context->SetupInstallPath),
        (ULONG)Context->SetupUninstallFilesOnly
        );

    if (Context->SetupNotFound)
    {
        Context->LastStatus = STATUS_NOT_FOUND;
        goto CleanupExit;
    }

    //
    // Roll back an interrupted update so the uninstall doesn't leave .bak/.new files behind.
    //

    SetupRecoverIncompleteUpdate(Context);

    //
    // Stop the application.
    //

    if (!NT_SUCCESS(status = SetupShutdownApplication(Context)))
    {
        Context->LastStatus = status;
        goto CleanupExit;
    }

    if (!Context->SetupUninstallFilesOnly)
    {
        //
        // Stop the kernel driver.
        //

        if (!NT_SUCCESS(status = SetupUninstallDriver(Context)))
        {
            Context->LastStatus = status;
            goto CleanupExit;
        }

        //
        // Remove all Windows Options (registry cleanup)
        //

        SetupDeleteWindowsOptions(Context);

        //
        // Remove Windows Error Reporting.
        //

        SetupDeleteLocalDumpsKey();

        //
        // Remove all shortcuts.
        //
        SetupDeleteShortcuts(Context, TRUE, TRUE);
    }

    //
    // Remove the uninstaller.
    //

    SetupDeleteUninstallFile(Context);

    //
    // Remove the ARP uninstall entry.
    //

    if (!Context->SetupUninstallFilesOnly)
        SetupDeleteUninstallKey(FALSE);

    //
    // Remove the previous installation.
    //

    {
        PPH_STRING realInstallPath;

        if (realInstallPath = SetupResolveInstallPath(Context->SetupInstallPath))
        {
            PH_STRINGREF installPath = Context->SetupInstallPath->sr;

            if (PhEndsWithStringRef(&installPath, &PhNtPathSeparatorString, FALSE))
                installPath.Length -= sizeof(WCHAR);

            // The install path is a link: remove the real directory it points to.
            if (!PhEqualStringRef(&realInstallPath->sr, &installPath, TRUE))
                SetupRemoveInstallDirectory(Context, realInstallPath);

            PhDereferenceObject(realInstallPath);
        }

        // Remove the install directory (or the now-dangling link itself).
        SetupRemoveInstallDirectory(Context, Context->SetupInstallPath);

        SetupDeleteMisplacedFiles(Context);
    }

    //
    // Don't report success when the application is still there.
    //

    if (!Context->NeedsReboot)
    {
        PPH_STRING applicationFileName = SetupCreateFullPath(Context->SetupInstallPath, L"\\SystemInformer.exe");
        BOOLEAN applicationExists = PhDoesFileExistWin32(PhGetString(applicationFileName));

        PhDereferenceObject(applicationFileName);

        if (applicationExists)
        {
            Context->LastStatus = STATUS_CANNOT_DELETE;
            goto CleanupExit;
        }
    }

    //
    // Remove the application data.
    //

    if (Context->SetupRemoveAppData)
    {
        SetupDeleteAppdataDirectory(Context);
    }

    //
    // Show the uninstall completed page.
    //

    UpdateLogWrite(
        L"Setup",
        L"Directory kept %lu, restart required %lu",
        (ULONG)Context->SetupKeptFiles,
        (ULONG)Context->NeedsReboot
        );

    SetupSetProgressText(Context, L"Uninstall complete.", NULL);
    SetupSetProgressValue(Context, 100);
    Context->SetupProgressActive = FALSE;
    PostMessage(Context->DialogHandle, SETUP_SHOWUNINSTALLFINAL, 0, 0);
    return STATUS_SUCCESS;

    //
    // Show the uninstall failed page.
    //

CleanupExit:
    UpdateLogWriteStatus(L"Setup", L"Uninstall", Context->LastStatus);
    SetupSetProgressText(Context, L"Uninstall failed.", NULL);
    Context->SetupProgressActive = FALSE;
    PostMessage(Context->DialogHandle, SETUP_SHOWUNINSTALLERROR, 0, 0);
    return Context->LastStatus;
}

/**
 * Callback for the uninstall confirmation task dialog.
 *
 * \param hwndDlg The task dialog window handle.
 * \param uMsg The notification message.
 * \param wParam Additional message information.
 * \param lParam Additional message information.
 * \param dwRefData The setup context.
 * \return S_OK to continue, otherwise an HRESULT value.
 */
HRESULT CALLBACK TaskDialogUninstallConfirmCallbackProc(
    _In_ HWND hwndDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _In_ LONG_PTR dwRefData
    )
{
    PPH_SETUP_CONTEXT context = (PPH_SETUP_CONTEXT)dwRefData;

    switch (uMsg)
    {
    case TDN_NAVIGATED:
        {
            PhCenterWindow(hwndDlg, NULL);

            if (!PhGetOwnTokenAttributes().Elevated)
            {
                SendMessage(hwndDlg, TDM_SET_BUTTON_ELEVATION_REQUIRED_STATE, IDYES, TRUE);
            }
        }
        break;
    case TDN_BUTTON_CLICKED:
        {
            if ((INT)wParam == IDYES)
            {
#ifndef FORCE_TEST_UPDATE_LOCAL_INSTALL
                if (PhGetOwnTokenAttributes().Elevated)
                {
                    ShowUninstallingPageDialog(context);
                    return S_FALSE;
                }
                else
                {
                    NTSTATUS status;
                    PPH_STRING applicationFileName;
                    PH_STRINGREF applicationCommandLine;

                    if (!NT_SUCCESS(status = PhGetProcessCommandLineStringRef(&applicationCommandLine)))
                    {
                        context->LastStatus = status;
                        return S_FALSE;
                    }
                    if (!(applicationFileName = PhGetApplicationFileNameWin32()))
                    {
                        context->LastStatus = STATUS_NO_MEMORY;
                        return S_FALSE;
                    }

                    if (NT_SUCCESS(status = PhShellExecuteEx(
                        hwndDlg,
                        PhGetString(applicationFileName),
                        PhGetStringRefZ(&applicationCommandLine),
                        NULL,
                        SW_SHOW,
                        PH_SHELL_EXECUTE_ADMIN,
                        0,
                        &context->SubProcessHandle
                        )))
                    {
                        ShowWindow(hwndDlg, SW_HIDE);
                    }
                    else
                    {
                        context->LastStatus = status;
                        PhDereferenceObject(applicationFileName);
                        return S_FALSE;
                    }
                }
#else
                ShowUninstallingPageDialog(context);
                return S_FALSE;
#endif
            }
        }
        break;
    case TDN_VERIFICATION_CLICKED:
        {
            context->SetupRemoveAppData = !!(BOOL)wParam;
        }
        break;
    }

    return S_OK;
}

/**
 * Callback for the uninstall error task dialog.
 *
 * \param hwndDlg The task dialog window handle.
 * \param uMsg The notification message.
 * \param wParam Additional message information.
 * \param lParam Additional message information.
 * \param dwRefData The setup context.
 * \return S_OK to continue, otherwise an HRESULT value.
 */
HRESULT CALLBACK TaskDialogUninstallErrorCallbackProc(
    _In_ HWND hwndDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _In_ LONG_PTR dwRefData
)
{
    PPH_SETUP_CONTEXT context = (PPH_SETUP_CONTEXT)dwRefData;

    switch (uMsg)
    {
    case TDN_BUTTON_CLICKED:
        {
            if ((INT)wParam == IDRETRY)
            {
                ShowUninstallingPageDialog(context);
                return S_FALSE;
            }
        }
        break;
    }

    return S_OK;
}

/**
 * Callback for the uninstall progress task dialog.
 *
 * \param hwndDlg The task dialog window handle.
 * \param uMsg The notification message.
 * \param wParam Additional message information.
 * \param lParam Additional message information.
 * \param dwRefData The setup context.
 * \return S_OK to continue, otherwise an HRESULT value.
 */
HRESULT CALLBACK TaskDialogUninstallCallbackProc(
    _In_ HWND hwndDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _In_ LONG_PTR dwRefData
    )
{
    PPH_SETUP_CONTEXT context = (PPH_SETUP_CONTEXT)dwRefData;

    switch (uMsg)
    {
    case TDN_NAVIGATED:
        {
            SendMessage(hwndDlg, TDM_SET_MARQUEE_PROGRESS_BAR, TRUE, 0);
            SendMessage(hwndDlg, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 1);

            PhCreateThread2(SetupUninstallBuild, context);
        }
        break;
    }

    return S_OK;
}

/**
 * Callback for the uninstall completed task dialog.
 *
 * \param hwndDlg The task dialog window handle.
 * \param uMsg The notification message.
 * \param wParam Additional message information.
 * \param lParam Additional message information.
 * \param dwRefData The setup context.
 * \return S_OK to continue, otherwise an HRESULT value.
 */
HRESULT CALLBACK TaskDialogUninstallCompleteCallbackProc(
    _In_ HWND hwndDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _In_ LONG_PTR dwRefData
    )
{
    PPH_SETUP_CONTEXT context = (PPH_SETUP_CONTEXT)dwRefData;

    switch (uMsg)
    {
    case TDN_NAVIGATED:
        SetupApplyDarkModeToPage(hwndDlg);
        SendMessage(hwndDlg, TDM_SET_PROGRESS_BAR_POS, 100, 0);
        break;
    }

    return S_OK;
}

/**
 * Shows the uninstall completed page.
 *
 * \param Context The setup context.
 */
VOID ShowUninstallCompletedPageDialog(
    _In_ PPH_SETUP_CONTEXT Context
    )
{
    TASKDIALOGCONFIG config;

    memset(&config, 0, sizeof(TASKDIALOGCONFIG));
    config.cbSize = sizeof(TASKDIALOGCONFIG);
    config.dwFlags = TDF_USE_HICON_MAIN | TDF_ALLOW_DIALOG_CANCELLATION | TDF_CAN_BE_MINIMIZED | TDF_SHOW_PROGRESS_BAR;
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    config.hMainIcon = Context->IconLargeHandle;
    config.pfCallback = TaskDialogUninstallCompleteCallbackProc;
    config.lpCallbackData = (LONG_PTR)Context;

    config.cxWidth = 200;
    config.pszWindowTitle = PhApplicationName;
    config.pszMainInstruction = L"System Informer has been uninstalled.";
    if (Context->NeedsReboot)
        config.pszContent = L"A reboot is required to complete the uninstall.";
    else
        config.pszContent = L"Click close to exit setup.";

    PhTaskDialogNavigatePage(Context->DialogHandle, &config);
}

/**
 * Shows the uninstall progress page.
 *
 * \param Context The setup context.
 */
VOID ShowUninstallingPageDialog(
    _In_ PPH_SETUP_CONTEXT Context
    )
{
    TASKDIALOGCONFIG config;

    memset(&config, 0, sizeof(TASKDIALOGCONFIG));
    config.cbSize = sizeof(TASKDIALOGCONFIG);
    config.dwFlags = TDF_USE_HICON_MAIN | TDF_ALLOW_DIALOG_CANCELLATION | TDF_CAN_BE_MINIMIZED | TDF_SHOW_MARQUEE_PROGRESS_BAR;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.hMainIcon = Context->IconLargeHandle;
    config.pfCallback = TaskDialogUninstallCallbackProc;
    config.lpCallbackData = (LONG_PTR)Context;

    config.cxWidth = 200;
    config.pszWindowTitle = PhApplicationName;
    config.pszMainInstruction = L"Uninstalling System Informer...";

    PhTaskDialogNavigatePage(Context->DialogHandle, &config);
}

/**
 * Shows the uninstall error page.
 *
 * \param Context The setup context.
 */
VOID ShowUninstallErrorPageDialog(
    _In_ PPH_SETUP_CONTEXT Context
    )
{
    TASKDIALOGCONFIG config;

    memset(&config, 0, sizeof(TASKDIALOGCONFIG));
    config.cbSize = sizeof(TASKDIALOGCONFIG);
    config.dwFlags = TDF_USE_HICON_MAIN | TDF_ALLOW_DIALOG_CANCELLATION | TDF_CAN_BE_MINIMIZED;
    config.dwCommonButtons = TDCBF_RETRY_BUTTON | TDCBF_CLOSE_BUTTON;
    config.hMainIcon = Context->IconLargeHandle;
    config.pfCallback = TaskDialogUninstallErrorCallbackProc;
    config.lpCallbackData = (LONG_PTR)Context;

    config.cxWidth = 200;
    config.pszWindowTitle = PhApplicationName;
    PPH_STRING statusMessage = NULL;

    if (Context->LastStatus)
        statusMessage = PhGetStatusMessage(Context->LastStatus, 0);
    if (statusMessage)
        config.pszMainInstruction = statusMessage->Buffer;
    else
        config.pszMainInstruction = L"Uninstall failed with an error.";
    config.pszContent = L"Click retry to try again or close to exit setup.";

    PhTaskDialogNavigatePage(Context->DialogHandle, &config);
}

/**
 * Shows the uninstall confirmation page.
 *
 * \param Context The setup context.
 */
VOID ShowUninstallPageDialog(
    _In_ PPH_SETUP_CONTEXT Context
    )
{
    TASKDIALOG_BUTTON buttonArray[] =
    {
        { IDYES, L"Uninstall" }
    };
    TASKDIALOGCONFIG config;

    memset(&config, 0, sizeof(TASKDIALOGCONFIG));
    config.cbSize = sizeof(TASKDIALOGCONFIG);
    config.dwFlags = TDF_USE_HICON_MAIN | TDF_ALLOW_DIALOG_CANCELLATION | TDF_CAN_BE_MINIMIZED;
    config.hMainIcon = Context->IconLargeHandle;
    config.pButtons = buttonArray;
    config.cButtons = ARRAYSIZE(buttonArray);
    config.pfCallback = TaskDialogUninstallConfirmCallbackProc;
    config.lpCallbackData = (LONG_PTR)Context;

    config.cxWidth = 200;
    config.pszWindowTitle = PhApplicationName;
    config.pszMainInstruction = PhApplicationName;
    config.pszContent = L"Are you sure you want to uninstall System Informer?";
    if (PhGetOwnTokenAttributes().Elevated)
        config.pszVerificationText = L"Remove application settings";
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.nDefaultButton = IDCANCEL;

    PhTaskDialogNavigatePage(Context->DialogHandle, &config);
}

