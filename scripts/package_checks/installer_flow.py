# Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

from __future__ import annotations

from package_checks.common import forbid_text, require_order, require_text


def check_installer_flow(
    errors: list[str],
    text: str,
    install_text: str,
    uninstall_text: str,
) -> None:
    label = "zhiyi-setup.nsi"
    for item in (
        "Function AcquireInstallerMutex",
        "Function PrepareInstallLifecycle",
        "Function CheckInstallVersion",
        "Function LoadPreparedInstallTarget",
        "Function CommitInstallLifecycle",
        "Function CollectInstallGarbage",
        "Function un.CommitInstallLifecycle",
        "Function un.ValidateInstallLifecycle",
        "Function CollectPreviousVersionLockNotice",
        "Function RecoverInterruptedInstall",
        "Function PrepareSystemImeUpdate",
        "Function WriteTransactionState",
        "Function RollbackInstall",
        "Function un.PrepareTransaction",
        "Function un.RollbackTransaction",
        "Function un.CheckFileLocks",
        "!insertmacro MUI_PAGE_FINISH",
        "!define MUI_FINISHPAGE_RUN_NOTCHECKED",
        "!define MUI_FINISHPAGE_NOREBOOTSUPPORT",
        'StrCpy $LockReportPath "$PLUGINSDIR\\zhiyi-locks.txt"',
        'StrCpy $InstallBaseDir "$PROGRAMFILES64\\ZhiyiIME"',
        'InstallDir "$PROGRAMFILES64\\ZhiyiIME"',
        "compare-version",
        '"$InstalledVersion" "${VERSION}"',
        "/ALLOWDOWNGRADE",
        'secure-install-root "$InstallBaseDir"',
        'validate-install-directory "$StageDir"',
        'IfFileExists "$InstallBaseDir\\maintenance\\install-state.json"',
        'IfFileExists "$InstallBaseDir\\$1\\install-manifest.json"',
        'lifecycle-prepare "$InstallBaseDir"',
        "lifecycle-prepared-target",
        'lifecycle-commit "$InstallBaseDir"',
        "lifecycle-gc",
        'lifecycle-uninstall "$InstallBaseDir"',
        "lifecycle-validate-uninstall",
        'ReadINIStr $LifecycleRemaining "$LifecycleResultPath" "lifecycle" "remaining"',
        'ReadINIStr $LifecycleUnknown "$LifecycleResultPath" "lifecycle" "unknown"',
        'StrCmp $LifecycleRemaining "0" +2',
        'StrCpy $UninstallCleanupWarning 1',
        'StrCpy $4 "$InstallBaseDir\\maintenance\\ime-$3-x64.pending"',
        'StrCpy $5 "$InstallBaseDir\\maintenance\\ime-$3-x86.pending"',
        'IfFileExists "$InstallBaseDir\\maintenance\\ime-*.pending"',
        "un_remove_system_ime_after_pending:",
    ):
        require_text(errors, text, item, label)

    require_order(
        errors,
        install_text,
        [
            "Call CheckInstallVersion",
            "Call PrepareInstallTarget",
            "Call CheckFreshInstallBase",
            "Call SecureInstallBase",
            "Call LoadPreparedInstallTarget",
            "Call CaptureServerState",
            "Call ReleaseInputProcessor",
            "Call StopServer",
            "Call RecoverInterruptedInstall",
            "Call PrepareInstallLifecycle",
            "Call CheckInstallDirectory",
            "Call SnapshotPreviousState",
            "!insertmacro InstallVersionPayload",
            "Call WriteTransactionState",
            'Rename "$StageDir" "$INSTDIR"',
            "Call RegisterNewTsf",
            "Call WriteInstallationRegistry",
            "Call CopyDefaultUserConfig",
            "Call ApplyInstallerLanguage",
            "Call ApplyExperienceProgram",
            "Call ApplyLanguages",
            "Call StartNewServer",
            "Call PrepareSystemImeUpdate",
            "Call WriteInstallMarker",
            "Call CollectPreviousVersionLockNotice",
            "Call CommitInstallLifecycle",
            'Delete "$INSTDIR\\${TRANSACTION_MARKER}"',
            "Call CollectInstallGarbage",
            "Call CopyNewSystemIme",
            "Call CopyMcpProgram",
        ],
        "Install lifecycle",
    )
    require_order(
        errors,
        uninstall_text,
        [
            "Call un.ReleaseInputProcessor",
            "Call un.StopServer",
            "Call un.CheckFileLocks",
            "Call un.ValidateInstallLifecycle",
            "Call un.PrepareTransaction",
            "Call un.PrepareSystemImeRemoval",
            "Call un.UnregisterInstalledTsf",
            'DeleteRegKey HKLM "${UNINSTALL_KEY}"',
            "Call un.RemoveSystemIme",
            "Call un.RemoveMcpProgram",
            "Call un.CommitInstallLifecycle",
        ],
        "Uninstall lifecycle",
    )
    require_order(
        errors,
        uninstall_text,
        [
            'Delete /REBOOTOK "$InstallBaseDir\\maintenance\\install-state.json"',
            'RMDir /REBOOTOK "$InstallBaseDir\\maintenance"',
            'RMDir /REBOOTOK "$InstallBaseDir"',
        ],
        "Uninstall root reboot cleanup",
    )

    for obsolete in (
        "CheckPreviousVersionLimit",
        "RecoverPendingSystemIme",
        "CleanupPreviousInstall",
        "WriteInstallLayoutState",
        "StageInstalledFiles",
        "DeleteStagedFiles",
        "BeginDeferredUninstall",
        "CommitDeferredUninstall",
        "MUI_UNPAGE_CONFIRM",
        "--prompt=",
        "INSTALL_PENDING_",
        'StrCmp $InstalledVersion "0.4.0" setup_mark_legacy_install',
        # Single-folder installs (before 0.6.0) are no longer upgraded in place.
        "UpgradeLegacyInstall",
        "LegacyUninstall",
        "LEGACY_",
    ):
        forbid_text(errors, text, obsolete, label)

    # The helper only edits a full user config: the default is copied first (a config with only
    # the helper's keys makes the server take a new user for an earlier one). The config is the
    # one the server reads: in the data folder chosen in Settings (DataDirectory), when there is one.
    forbid_text(errors, text, "$PROFILE\\zhiyi\\default.json", "User config path")
    if "default.json" in install_text:
        errors.append("Install section: the user config is copied only by CopyDefaultUserConfig")
    init_start = text.find("Function .onInit")
    init_end = text.find("FunctionEnd", init_start)
    if init_start < 0 or init_end < 0:
        errors.append("Installer init: missing .onInit")
    else:
        require_order(
            errors,
            text[init_start:init_end],
            [
                "Call LoadUserConfigPath",
                "Call ChooseInstallerLanguage",
                "Call LoadExperienceProgram",
                "Call LoadLanguageDefaults",
            ],
            "Installer init",
        )

    # Languages and input methods (issue #62): two pages after the folder (the languages, then
    # the quick setup), on a first install only; the choice (or, silent, the preselection) is
    # written on a first install only, never by an update.
    require_order(
        errors,
        text,
        ["!insertmacro MUI_PAGE_DIRECTORY", "Page custom LanguagePage LanguagePageLeave",
         "Page custom LanguageSetupPage LanguageSetupPageLeave",
         "Page custom ExperiencePage ExperiencePageLeave"],
        "Installer pages",
    )
    for name in ("LanguagePage", "LanguageSetupPage", "ApplyLanguages"):
        start = text.find(f"Function {name}\n")
        end = text.find("FunctionEnd", start)
        if start < 0 or end < 0:
            errors.append(f"Languages page: missing {name}")
            continue
        require_order(
            errors,
            text[start:end],
            ["${If} $UpdateMode == 1", "${OrIf} $FirstInstall != 1"],
            f"Languages page: {name}",
        )
    require_text(
        errors,
        text,
        'set-languages "$UserConfigPath" $0 $2 $3 $4$5',
        "Languages page",
    )
    config_start = text.find("Function LoadUserConfigPath")
    config_end = text.find("FunctionEnd", config_start)
    if config_start < 0 or config_end < 0:
        errors.append("User config path: missing LoadUserConfigPath")
    else:
        require_order(
            errors,
            text[config_start:config_end],
            [
                'StrCpy $UserDataDir "$PROFILE\\zhiyi"',
                'ReadRegStr $0 HKCU "Software\\ZhiyiIME" "DataDirectory"',
                'StrCpy $UserDataDir "$0\\zhiyi"',
                'StrCpy $UserConfigPath "$UserDataDir\\default.json"',
                "StrCpy $FirstInstall 1",
            ],
            "User config path",
        )
    copy_start = text.find("Function CopyDefaultUserConfig")
    copy_end = text.find("FunctionEnd", copy_start)
    if copy_start < 0 or copy_end < 0:
        errors.append("User config copy: missing CopyDefaultUserConfig")
    else:
        require_order(
            errors,
            text[copy_start:copy_end],
            [
                'CreateDirectory "$UserDataDir"',
                '${IfNot} ${FileExists} "$UserConfigPath"',
                'CopyFiles /SILENT /FILESONLY "$INSTDIR\\data\\default.json" "$UserDataDir"',
            ],
            "User config copy",
        )

    # The directory page judges the picked base folder as the install section does: a folder
    # holding only versions an uninstall left for the next restart is accepted, as with /D=.
    page_start = text.find("Function ValidateInstallDirectory")
    page_end = text.find("FunctionEnd", page_start)
    if page_start < 0 or page_end < 0:
        errors.append("Directory page: missing ValidateInstallDirectory")
    else:
        page_block = text[page_start:page_end]
        require_order(
            errors,
            page_block,
            ['StrCpy $InstallBaseDir "$INSTDIR"', "Call CheckFreshInstallBase", "Pop $0"],
            "Directory page",
        )
        if "Call CheckInstallDirectory" in page_block:
            errors.append("Directory page: must not reject a base folder the install accepts")

    fresh_start = text.find("Function CheckFreshInstallBase")
    fresh_end = text.find("FunctionEnd", fresh_start)
    if fresh_start < 0 or fresh_end < 0:
        errors.append("Fresh install directory: missing function")
    else:
        fresh_block = text[fresh_start:fresh_end]
        require_order(
            errors,
            fresh_block,
            [
                'FindFirst $0 $1 "$InstallBaseDir\\*"',
                'StrCmp $1 "." fresh_install_base_next',
                'StrCmp $1 "maintenance" fresh_install_base_next',
                'StrCmp $1 "zhiyi-mcp.exe" fresh_install_base_next',
                'IfFileExists "$InstallBaseDir\\$1\\install-manifest.json"',
                'FindClose $0',
                "$(L_083)",  # 所选产品目录包含不属于知意输入法的文件
                "fresh_install_base_next:",
                "FindNext $0 $1",
                "fresh_install_base_empty:",
                "fresh_install_base_ready:",
                "Push 1",
            ],
            "Fresh install directory",
        )

    # zhiyi-mcp.exe in the install base may be running: only a new name may be queued for deletion at
    # the next restart, never the fixed path (a later installation has its program there).
    forbid_text(errors, text, 'Delete /REBOOTOK "$InstallBaseDir\\zhiyi-mcp.exe"', "MCP program")
    require_text(errors, text, 'Rename "$InstallBaseDir\\zhiyi-mcp.exe" "$1"', "MCP program")

    # The install finish page never asks to restart; the uninstall one offers restart now /
    # later when files in use are left for the next restart (later preselected).
    if text.count("!define MUI_FINISHPAGE_NOREBOOTSUPPORT") != 1:
        errors.append("Finish pages: only the install finish page suppresses restart choices")
    if text.count("!define MUI_FINISHPAGE_REBOOTLATER_DEFAULT") != 1:
        errors.append("Finish pages: the uninstall restart choice must default to later")
    if text.count('StrCpy $LifecycleResultPath "$PLUGINSDIR\\zhiyi-lifecycle.ini"') != 2:
        errors.append("Lifecycle result path: must be initialized after each InitPluginsDir")

    # /D=<folder> (silent installs, package managers) sets $INSTDIR before .onInit; only an
    # existing install may replace it there.
    forbid_text(errors, text, 'StrCpy $INSTDIR "$PROGRAMFILES', "Command-line install folder")

    lock_start = text.find("Function un.CheckFileLocks")
    lock_end = text.find("FunctionEnd", lock_start)
    if lock_start < 0 or lock_end < 0:
        errors.append("Uninstall lock check: missing function")
    else:
        lock_block = text[lock_start:lock_end]
        for obsolete in ("MessageBox", "Abort", "un_lock_retry"):
            forbid_text(errors, lock_block, obsolete, "Uninstall lock check")

    registry_start = text.find("Function WriteInstallationRegistry")
    registry_end = text.find("FunctionEnd", registry_start)
    if registry_start < 0 or registry_end < 0:
        errors.append("Installation registry: missing function")
    else:
        forbid_text(
            errors,
            text[registry_start:registry_end],
            'WriteRegStr HKLM "${UNINSTALL_KEY}" "PreviousInstallLocation"',
            "Installation registry",
        )

    require_order(
        errors,
        text,
        [
            "Function un.ConfirmPage",
            "$(L_077)",  # 用户配置和词库默认保留
            "$(L_078)",  # 删除用户配置和词库数据
            "$(L_079)",  # 勾选后会永久删除哪些数据
            'SendMessage $0 ${WM_SETTEXT} 0 "STR:$(L_080)"',  # 卸载
            "Function un.ToggleRemoveUserDataWarning",
            "ShowWindow $UninstallRemoveUserDataWarning ${SW_SHOW}",
        ],
        "Uninstall confirmation page",
    )

    # The ticked box deletes the user data and the whole local data folder through the helper, which
    # checks the folder's name and does not follow links; without it only caches and the models that are
    # downloaded again (translator, uni) go.
    require_order(
        errors,
        uninstall_text,
        [
            "${If} $UninstallRemoveUserData == ${BST_CHECKED}",
            "Push $UninstallUserDataDir",
            "Call un.DeleteDataFolder",
            "Push $UninstallLocalDataDir",
            "Call un.DeleteDataFolder",
            "Call un.DeleteStoreAppLogs",
            'Push "$UninstallChosenDir\\zhiyi"',
            "Call un.DeleteDataFolder",
            'DeleteRegValue HKCU "Software\\ZhiyiIME" "DataDirectory"',
            'StrCpy $UninstallDataLeft "$UninstallDataLeft$\\r$\\n$UninstallChosenDir\\zhiyi"',
            "${Else}",
            '${If} $UninstallLocalDataDir != ""',
            'RMDir /r "$UninstallLocalDataDir\\laya-cache"',
            'RMDir /r "$UninstallLocalDataDir\\uni"',
            'RMDir /r "$UninstallLocalDataDir\\uni-1.7b"',
            'RMDir /r "$UninstallChosenDir\\zhiyi\\local\\laya-cache"',
            'RMDir /r "$UninstallChosenDir\\zhiyi\\local\\uni"',
            'RMDir /r "$UninstallChosenDir\\zhiyi\\local\\uni-1.7b"',
            'MessageBox MB_ICONINFORMATION "$(L_180)',
        ],
        "Uninstall user data",
    )
    if "un.Delete" in install_text or "delete-data-folder" in install_text:
        errors.append("Install section: must never delete the user's data")
    for unsafe in (
        'RMDir /r "$UninstallUserDataDir"',
        'RMDir /r "$UninstallLocalDataDir"',
        'RMDir /r "$UninstallChosenDir"',
        'RMDir /r "$UninstallChosenDir\\zhiyi"',
    ):
        forbid_text(errors, text, unsafe, "Uninstall user data")
    # Both sections run with SetShellVarContext all, where $LOCALAPPDATA is C:/ProgramData.
    forbid_text(errors, uninstall_text, "$LOCALAPPDATA", "Uninstall user data")
    require_order(
        errors,
        text[text.find("Function un.onInit"):],
        [
            "SetShellVarContext current",
            'StrCpy $UninstallLocalDataDir "$LOCALAPPDATA\\zhiyi"',
            "SetShellVarContext all",
        ],
        "Uninstall local data folder",
    )
