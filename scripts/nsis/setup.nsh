Function AcquireInstallerMutex
    System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Global\ZhiyiIME.Installation") p .r1 ?e'
    Pop $0
    ${If} $1 == 0
        StrCpy $FailureMessage "$(L_060)"
        IfSilent installer_mutex_failed_silent
            MessageBox MB_ICONSTOP "$FailureMessage"
        installer_mutex_failed_silent:
        DetailPrint "$FailureMessage"
        SetErrorLevel 1
        Abort
    ${EndIf}
    ${If} $0 == ${ERROR_ALREADY_EXISTS}
        StrCpy $FailureMessage "$(L_061)"
        IfSilent installer_already_running_silent
            MessageBox MB_ICONSTOP "$FailureMessage"
        installer_already_running_silent:
        DetailPrint "$FailureMessage"
        SetErrorLevel 1
        Abort
    ${EndIf}
    StrCpy $InstallMutexHandle $1
FunctionEnd

; Language dialog. Preselected: the settings language (ui.language in the user config, so an
; upgrade keeps it), else NSIS's match of the Windows UI language. Silent installs skip it.
Function ChooseInstallerLanguage
    InitPluginsDir
    SetOutPath "$PLUGINSDIR"
    File /oname=zhiyi-installer-helper.exe "zhiyi-installer-helper.exe"
    nsExec::ExecToStack '"$PLUGINSDIR\zhiyi-installer-helper.exe" get-ui-language "$PROFILE\zhiyi\default.json"'
    Pop $0
    Pop $1
    ${If} $0 == "0"
        ${If} $1 == "zh-CN"
            StrCpy $LANGUAGE ${LANG_SIMPCHINESE}
        ${ElseIf} $1 == "en-US"
            StrCpy $LANGUAGE ${LANG_ENGLISH}
        ${EndIf}
    ${EndIf}
    ${If} $UpdateMode != 1  ; an update keeps the language
        !insertmacro MUI_LANGDLL_DISPLAY
    ${EndIf}
FunctionEnd

; Update mode (/UPDATE): started by Settings > Updates after the user chose to update. No
; questions before installing (language, folder and privacy choices stay as they are).
Function SkipPageInUpdateMode
    ${If} $UpdateMode == 1
        Abort
    ${EndIf}
FunctionEnd

; Update mode: settings opens again, not elevated (through Explorer), and reports the update
; (update-state.json). The finish page stays only when programs or a restart are still needed.
Function FinishPagePre
    ${If} $UpdateMode == 1
        Exec '"$WINDIR\explorer.exe" "$INSTDIR\zhiyi-settings.exe"'
        StrCmp $InstallLockNotice "1" finish_page_pre_show
        IfRebootFlag finish_page_pre_show
        Abort
        finish_page_pre_show:
    ${EndIf}
FunctionEnd

; User experience improvement program, two tiers (docs\privacy.md): the program (basic
; information) and input collection, which needs the program. Both unchecked unless the user
; chose them before; silent installs keep the current answers.
Function LoadExperienceProgram
    StrCpy $ExperienceProgram ${BST_UNCHECKED}
    StrCpy $CollectInput ${BST_UNCHECKED}
    nsExec::ExecToStack '"$PLUGINSDIR\zhiyi-installer-helper.exe" get-privacy "$PROFILE\zhiyi\default.json"'
    Pop $0
    Pop $1
    ${If} $0 == "0"
        ${If} $1 == "on on"
            StrCpy $ExperienceProgram ${BST_CHECKED}
            StrCpy $CollectInput ${BST_CHECKED}
        ${ElseIf} $1 == "on off"
        ${OrIf} $1 == "on unset"
            StrCpy $ExperienceProgram ${BST_CHECKED}
        ${EndIf}
    ${EndIf}
FunctionEnd

Function ExperiencePage
    ${If} $UpdateMode == 1
        Abort
    ${EndIf}
    !insertmacro MUI_HEADER_TEXT "$(L_109)" "$(L_110)"
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == error
        Abort
    ${EndIf}
    ${NSD_CreateCheckbox} 0u 0u -10u 12u "$(L_113)"
    Pop $ExperienceCheckbox
    ${NSD_SetState} $ExperienceCheckbox $ExperienceProgram
    ${NSD_OnClick} $ExperienceCheckbox ExperienceCheckboxClick
    ${NSD_CreateLabel} 12u 14u -22u 18u "$(L_111)"
    Pop $0
    ${NSD_CreateCheckbox} 0u 38u -10u 12u "$(L_115)"
    Pop $CollectInputCheckbox
    ${NSD_SetState} $CollectInputCheckbox $CollectInput
    ${NSD_OnClick} $CollectInputCheckbox CollectInputCheckboxClick
    ${NSD_CreateLabel} 12u 52u -22u 18u "$(L_112)"
    Pop $0
    ${NSD_CreateLabel} 0u 80u -10u 18u "$(L_114)"
    Pop $0
    ; The full list of what each tier records (docs on GitHub, in the setup language).
    ${NSD_CreateLink} 0u 102u -10u 12u "$(L_117)"
    Pop $0
    ${NSD_OnClick} $0 OpenPrivacyDocument
    nsDialogs::Show
FunctionEnd

; Model plugins (docs\model-plugins.md): experimental and off by default. Nothing is chosen here;
; the page says what a plugin can see, as Settings does. Not shown by update or silent installs.
Function PluginNoticePage
    ${If} $UpdateMode == 1
        Abort
    ${EndIf}
    !insertmacro MUI_HEADER_TEXT "$(L_119)" "$(L_120)"
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == error
        Abort
    ${EndIf}
    ${NSD_CreateLabel} 0u 0u -10u 122u "$(L_121)"
    Pop $0
    ${NSD_CreateLink} 0u 128u -10u 12u "$(L_122)"
    Pop $0
    ${NSD_OnClick} $0 OpenPrivacyDocument
    nsDialogs::Show
FunctionEnd

Function OpenPrivacyDocument
    Pop $0
    ExecShell "open" "$(L_118)"
FunctionEnd

; Unchecking the program unchecks input collection.
Function ExperienceCheckboxClick
    Pop $0
    ${NSD_GetState} $ExperienceCheckbox $1
    ${If} $1 != ${BST_CHECKED}
        ${NSD_SetState} $CollectInputCheckbox ${BST_UNCHECKED}
    ${EndIf}
FunctionEnd

; Checking input collection asks first, then checks the program too.
Function CollectInputCheckboxClick
    Pop $0
    ${NSD_GetState} $CollectInputCheckbox $1
    ${If} $1 == ${BST_CHECKED}
        MessageBox MB_YESNO|MB_ICONEXCLAMATION|MB_DEFBUTTON2 "$(L_116)" IDYES collect_input_confirmed
        ${NSD_SetState} $CollectInputCheckbox ${BST_UNCHECKED}
        Return
        collect_input_confirmed:
        ${NSD_SetState} $ExperienceCheckbox ${BST_CHECKED}
    ${EndIf}
FunctionEnd

Function ExperiencePageLeave
    ${NSD_GetState} $ExperienceCheckbox $ExperienceProgram
    ${NSD_GetState} $CollectInputCheckbox $CollectInput
FunctionEnd

Function ApplyExperienceProgram
    ${If} $UpdateMode == 1
        Return
    ${EndIf}
    StrCpy $0 "off"
    ${If} $ExperienceProgram == ${BST_CHECKED}
        StrCpy $0 "on"
    ${EndIf}
    StrCpy $2 "off"
    ${If} $CollectInput == ${BST_CHECKED}
        StrCpy $2 "on"
    ${EndIf}
    nsExec::Exec '"$PLUGINSDIR\zhiyi-installer-helper.exe" set-privacy "$PROFILE\zhiyi\default.json" $0 $2'
    Pop $1
    ${If} $1 != "0"
        DetailPrint "Experience program settings not changed ($1)"
    ${EndIf}
FunctionEnd

; The chosen language: kept for the uninstaller and made the settings language (unless the
; settings follow Windows and Windows already gives that language). Not fatal.
Function ApplyInstallerLanguage
    WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallerLanguage" "$LANGUAGE"
    ${If} $UpdateMode == 1
        Return
    ${EndIf}
    StrCpy $0 "en-US"
    ${If} $LANGUAGE == ${LANG_SIMPCHINESE}
        StrCpy $0 "zh-CN"
    ${EndIf}
    nsExec::Exec '"$PLUGINSDIR\zhiyi-installer-helper.exe" set-ui-language "$PROFILE\zhiyi\default.json" $0'
    Pop $1
    ${If} $1 != "0"
        DetailPrint "Settings language not changed ($1)"
    ${EndIf}
FunctionEnd

Function .onInit
    StrCpy $InstallLockNotice 0
    StrCpy $InstallLockDetailsVisible 0
    StrCpy $LockReportText ""
    StrCpy $ServerRestartResult 0
    StrCpy $InstallStateVerified 1
    StrCpy $InstallBaseHandle 0
    StrCpy $InstallMutexHandle 0
    StrCpy $InstalledVersion ""
    StrCpy $AllowDowngrade 0
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/ALLOWDOWNGRADE" $1
    ${IfNot} ${Errors}
        StrCpy $AllowDowngrade 1
    ${EndIf}
    StrCpy $UpdateMode 0
    ClearErrors
    ${GetOptions} $0 "/UPDATE" $1
    ${IfNot} ${Errors}
        StrCpy $UpdateMode 1
    ${EndIf}
    StrCpy $InitialServerWasRunning 0
    StrCpy $TransactionServerWasRunning ""
    StrCpy $ServerStopResult 0
    StrCpy $ServerProcessId 0
    StrCpy $InstallBaseDir "$PROGRAMFILES64\ZhiyiIME"
    StrCpy $PreviousInstallDir ""
    StrCpy $MultiVersionInstall 0
    StrCpy $ActiveServerDir "$PROGRAMFILES64\ZhiyiIME"
    StrCpy $StateInstallDir "$PROGRAMFILES64\ZhiyiIME"
    StrCpy $InstallTargetDir "$PROGRAMFILES64\ZhiyiIME\${VERSION}"
    StrCpy $InstallTargetPrepared 0
    StrCpy $OldTipX64Present 0
    StrCpy $OldTipX86Present 0
    StrCpy $LifecycleScheduled 0
    ${IfNot} ${RunningX64}
        StrCpy $FailureMessage "$(L_062)"
        IfSilent installer_requires_x64_silent
            MessageBox MB_ICONSTOP "$FailureMessage"
        installer_requires_x64_silent:
        DetailPrint "$FailureMessage"
        SetErrorLevel 1
        Abort
    ${EndIf}

    Call AcquireInstallerMutex
    Call ChooseInstallerLanguage
    Call LoadExperienceProgram
    SetShellVarContext all
    SetRegView 64
    ; $INSTDIR is InstallDir or the /D= folder: a fresh install goes there, checked like a
    ; folder picked on the directory page (CheckFreshInstallBase, SecureInstallBase).
    StrCpy $RegisteredInstallDir ""
    ClearErrors
    ReadRegStr $0 HKLM "${UNINSTALL_KEY}" "InstallLocation"
    ${IfNot} ${Errors}
    ${AndIf} $0 != ""
        StrCpy $RegisteredInstallDir $0
        StrCpy $PreviousInstallDir $0
        StrCpy $INSTDIR $0
        ClearErrors
        ReadRegStr $InstalledVersion HKLM "${UNINSTALL_KEY}" "DisplayVersion"
        ${If} ${Errors}
            StrCpy $InstalledVersion ""
        ${EndIf}
        ClearErrors
        ReadRegStr $1 HKLM "${UNINSTALL_KEY}" "InstallBaseLocation"
        ${IfNot} ${Errors}
        ${AndIf} $1 != ""
            StrCpy $InstallBaseDir $1
        ${Else}
            StrCpy $InstallBaseDir $0
        ${EndIf}
        ; Only installs with the per-version layout (0.6.0 and later) are upgraded.
        IfFileExists "$InstallBaseDir\maintenance\install-state.json" setup_lifecycle_install
        StrCpy $FailureMessage \
            "$(L_063)"
        IfSilent setup_unknown_install_silent
            MessageBox MB_ICONSTOP "$FailureMessage"
        setup_unknown_install_silent:
        DetailPrint "$FailureMessage"
        SetErrorLevel 1
        Abort
        setup_lifecycle_install:
        StrCpy $INSTDIR $InstallBaseDir
        StrCpy $InstallTargetDir "$InstallBaseDir\${VERSION}"
        StrCpy $MultiVersionInstall 1
    ${EndIf}
FunctionEnd

Function CheckInstallVersion
    StrCmp $InstalledVersion "" check_install_version_done
    nsExec::Exec \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" compare-version \
        "$InstalledVersion" "${VERSION}"'
    Pop $0
    StrCmp $0 "0" check_install_version_done
    StrCmp $0 "1" check_install_version_done
    StrCmp $0 "2" check_install_version_downgrade
        StrCpy $FailureMessage \
            "$(L_064)"
        Goto check_install_version_failed

    check_install_version_downgrade:
    StrCmp $AllowDowngrade "1" check_install_version_done
    IfSilent check_install_version_silent_downgrade
        MessageBox MB_YESNO|MB_ICONEXCLAMATION|MB_DEFBUTTON2 \
            "$(L_065)" \
            IDYES check_install_version_done
        StrCpy $FailureMessage "$(L_066)"
        Goto check_install_version_cancelled
    check_install_version_silent_downgrade:
    StrCpy $FailureMessage \
        "$(L_067)"
    check_install_version_failed:
    IfSilent check_install_version_report
        MessageBox MB_ICONSTOP "$FailureMessage"
    check_install_version_report:
    DetailPrint "$FailureMessage"
    check_install_version_cancelled:
    SetErrorLevel 2
    Abort
    check_install_version_done:
FunctionEnd

Function RefreshInstallLayoutAfterRecovery
    StrCpy $RegisteredInstallDir ""
    StrCpy $PreviousInstallDir ""
    StrCpy $MultiVersionInstall 0
    ClearErrors
    ReadRegStr $0 HKLM "${UNINSTALL_KEY}" "InstallLocation"
    IfErrors refresh_install_layout_fresh
    StrCmp $0 "" refresh_install_layout_fresh

    StrCpy $RegisteredInstallDir $0
    StrCpy $PreviousInstallDir $0
    StrCpy $ActiveServerDir $0
    StrCpy $StateInstallDir $0
    StrCpy $MultiVersionInstall 1
    ClearErrors
    ReadRegStr $1 HKLM "${UNINSTALL_KEY}" "InstallBaseLocation"
    ${IfNot} ${Errors}
    ${AndIf} $1 != ""
        StrCpy $InstallBaseDir $1
    ${Else}
        StrCpy $InstallBaseDir $0
    ${EndIf}
    StrCpy $InstallTargetDir "$InstallBaseDir\${VERSION}"
    StrCpy $INSTDIR $InstallTargetDir
    Return

    refresh_install_layout_fresh:
    StrCpy $ActiveServerDir $InstallBaseDir
    StrCpy $StateInstallDir $InstallBaseDir
    StrCpy $InstallTargetDir "$InstallBaseDir\${VERSION}"
    StrCpy $INSTDIR $InstallTargetDir
FunctionEnd

Function un.AcquireInstallerMutex
    System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Global\ZhiyiIME.Installation") p .r1 ?e'
    Pop $0
    ${If} $1 == 0
        StrCpy $FailureMessage "$(L_068)"
        IfSilent un_mutex_failed_silent
            MessageBox MB_ICONSTOP "$FailureMessage"
        un_mutex_failed_silent:
        DetailPrint "$FailureMessage"
        SetErrorLevel 1
        Abort
    ${EndIf}
    ${If} $0 == ${ERROR_ALREADY_EXISTS}
        StrCpy $FailureMessage "$(L_061)"
        IfSilent un_already_running_silent
            MessageBox MB_ICONSTOP "$FailureMessage"
        un_already_running_silent:
        DetailPrint "$FailureMessage"
        SetErrorLevel 1
        Abort
    ${EndIf}
FunctionEnd

Function un.onInit
    Call un.AcquireInstallerMutex
    SetShellVarContext all
    SetRegView 64
    StrCpy $UninstallServerWasRunning 0
    StrCpy $UninstallServerStopResult 0
    StrCpy $UninstallRemoveUserData 0
    StrCpy $UninstallCleanupWarning 0
    StrCpy $UninstallUserDataDir "$PROFILE\zhiyi"
    ; The chosen data folder (Settings > General), when there is one.
    ClearErrors
    ReadRegStr $0 HKCU "Software\ZhiyiIME" "DataDirectory"
    ${If} $0 != ""
    ${AndIf} ${FileExists} "$0\zhiyi\*.*"
        StrCpy $UninstallUserDataDir "$0\zhiyi"
    ${EndIf}
    ; The language chosen at installation (else NSIS's match of the Windows UI language).
    ClearErrors
    ReadRegStr $0 HKLM "${UNINSTALL_KEY}" "InstallerLanguage"
    ${IfNot} ${Errors}
    ${AndIf} $0 != ""
        StrCpy $LANGUAGE $0
    ${EndIf}
    StrCpy $InstallBaseDir "$INSTDIR"
    ClearErrors
    ReadRegStr $InstallBaseDir HKLM "${UNINSTALL_KEY}" "InstallBaseLocation"
    ${If} ${Errors}
    ${OrIf} $InstallBaseDir == ""
        StrCpy $InstallBaseDir "$INSTDIR"
    ${EndIf}
FunctionEnd

Function ToggleInstallLockDetails
    Pop $0
    StrCmp $InstallLockDetailsVisible "1" hide_install_lock_details

    ShowWindow $InstallLockDetailsText ${SW_SHOW}
    ${NSD_SetText} $InstallLockDetailsButton "$(L_069)"
    StrCpy $InstallLockDetailsVisible 1
    Return

    hide_install_lock_details:
        ShowWindow $InstallLockDetailsText ${SW_HIDE}
        ${NSD_SetText} $InstallLockDetailsButton "$(L_070)"
        StrCpy $InstallLockDetailsVisible 0
FunctionEnd

Function FinishPageShow
    StrCpy $InstallLockDetailsVisible 0
    ${If} $UpdateMode == 1
        ShowWindow $mui.FinishPage.Run ${SW_HIDE}  ; settings already opened (FinishPagePre)
    ${EndIf}
    StrCmp $InstallLockNotice "1" finish_page_occupied
    IfRebootFlag finish_page_reboot finish_page_done

    finish_page_occupied:
        IfRebootFlag finish_page_occupied_reboot finish_page_occupied_only
    finish_page_occupied_reboot:
        ${NSD_SetText} $mui.FinishPage.Text \
            "$(L_071)"
        Goto finish_page_create_details
    finish_page_occupied_only:
        ${NSD_SetText} $mui.FinishPage.Text \
            "$(L_072)"
    finish_page_create_details:
        ${NSD_CreateButton} 120u 108u 76u 16u "$(L_070)"
        Pop $InstallLockDetailsButton
        ${NSD_OnClick} $InstallLockDetailsButton ToggleInstallLockDetails
        ${NSD_CreateMLText} 120u 130u 195u 42u "$LockReportText"
        Pop $InstallLockDetailsText
        ${NSD_Edit_SetReadOnly} $InstallLockDetailsText 1
        ShowWindow $InstallLockDetailsText ${SW_HIDE}
        Goto finish_page_done

    finish_page_reboot:
        ${NSD_SetText} $mui.FinishPage.Text \
            "$(L_073)"
    finish_page_done:
FunctionEnd

Function un.ConfirmPage
    !insertmacro MUI_HEADER_TEXT "$(L_074)" "$(L_075)"
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == error
        Abort
    ${EndIf}

    ; Negative widths leave the same margin on the right, so long lines wrap inside the page.
    ${NSD_CreateLabel} 20u 16u -40u 28u \
        "$(L_076)"
    Pop $0
    ${NSD_CreateLabel} 20u 48u -40u 24u \
        "$(L_077)"
    Pop $0
    ${NSD_CreateCheckbox} 20u 82u -40u 20u "$(L_078)"
    Pop $UninstallRemoveUserDataCheckbox
    ${NSD_SetState} $UninstallRemoveUserDataCheckbox $UninstallRemoveUserData
    ${NSD_CreateLabel} 38u 106u -58u 18u "$(L_079)"
    Pop $UninstallRemoveUserDataWarning
    ${NSD_OnClick} $UninstallRemoveUserDataCheckbox un.ToggleRemoveUserDataWarning
    StrCmp $UninstallRemoveUserData "${BST_CHECKED}" un_remove_user_data_warning_ready
        ShowWindow $UninstallRemoveUserDataWarning ${SW_HIDE}
    un_remove_user_data_warning_ready:
    GetDlgItem $0 $HWNDPARENT 1
    ; "STR:" must be written here: inside a language string it is shown as text (empty button).
    SendMessage $0 ${WM_SETTEXT} 0 "STR:$(L_080)"
    nsDialogs::Show
FunctionEnd

Function un.ConfirmPageLeave
    ${NSD_GetState} $UninstallRemoveUserDataCheckbox $UninstallRemoveUserData
FunctionEnd

Function un.ToggleRemoveUserDataWarning
    Pop $0
    ${NSD_GetState} $UninstallRemoveUserDataCheckbox $1
    StrCmp $1 "${BST_CHECKED}" un_show_remove_user_data_warning
        ShowWindow $UninstallRemoveUserDataWarning ${SW_HIDE}
        Return
    un_show_remove_user_data_warning:
    ShowWindow $UninstallRemoveUserDataWarning ${SW_SHOW}
FunctionEnd

Function un.FinishPageShow
    StrCmp $UninstallCleanupWarning "1" un_finish_page_warning
    IfRebootFlag un_finish_page_deferred un_finish_page_done
    un_finish_page_deferred:
        ${NSD_SetText} $mui.FinishPage.Text \
            "$(L_002)"
        Goto un_finish_page_done
    un_finish_page_warning:
        ${NSD_SetText} $mui.FinishPage.Text \
            "$(L_081)"
    un_finish_page_done:
FunctionEnd

Function CheckInstallDirectory
    StrCpy $ExistingInstall 0
    IfFileExists "$INSTDIR\${INSTALL_MARKER}" install_directory_owned
    StrCmp $RegisteredInstallDir "$INSTDIR" 0 install_directory_scan_start
    IfFileExists "$INSTDIR\zhiyi-server.exe" 0 install_directory_scan_start
    IfFileExists "$INSTDIR\zhiyi_tsf_x64.dll" 0 install_directory_scan_start
    IfFileExists "$INSTDIR\uninstall.exe" install_directory_owned

    install_directory_scan_start:
    IfFileExists "$INSTDIR\zhiyi-resources.dll" 0 install_directory_scan_contents
    IfFileExists "$INSTDIR\zhiyi_tsf_x64.dll" install_directory_owned
    IfFileExists "$INSTDIR\zhiyi_tsf_x86.dll" install_directory_owned

    install_directory_scan_contents:
    FindFirst $0 $1 "$INSTDIR\*"
    IfErrors install_directory_ready
    install_directory_scan:
        StrCmp $1 "." install_directory_next
        StrCmp $1 ".." install_directory_next
        StrCmp $1 "${RUNTIME_MARKER}" install_directory_next
        FindClose $0
        StrCpy $FailureMessage \
            "$(L_082)"
        Push 0
        Return
    install_directory_next:
        ClearErrors
        FindNext $0 $1
        IfErrors install_directory_empty
        Goto install_directory_scan
    install_directory_empty:
        FindClose $0
        Goto install_directory_ready

    install_directory_owned:
        StrCpy $ExistingInstall 1
    install_directory_ready:
    Push 1
FunctionEnd

Function ValidateInstallDirectory
    ${If} $RegisteredInstallDir != ""
        StrCpy $MultiVersionInstall 1
        StrCpy $PreviousInstallDir $RegisteredInstallDir
        StrCpy $InstallTargetPrepared 1
        Push 1
        Return
    ${EndIf}
    StrCpy $InstallBaseDir "$INSTDIR"
    ; The folder picked here is the install base, judged as the install section judges it (and
    ; as a silent install with /D= is): empty, or only Zhiyi's own version folders and markers,
    ; such as the versions an uninstall left for the next restart. The version folder itself is
    ; checked with CheckInstallDirectory in the section.
    Call CheckFreshInstallBase
    Pop $0
    StrCmp $0 "1" install_directory_valid
        MessageBox MB_ICONSTOP "$FailureMessage"
        Abort
    install_directory_valid:
    StrCpy $InstallTargetDir "$InstallBaseDir\${VERSION}"
    StrCpy $INSTDIR $InstallTargetDir
    StrCpy $InstallTargetPrepared 1
    Return
FunctionEnd

Function SetTransactionPaths
    StrCpy $StageDir "$InstallBaseDir\update"
    StrCpy $LockReportPath "$PLUGINSDIR\zhiyi-locks.txt"
FunctionEnd

Function CheckFreshInstallBase
    ${If} $MultiVersionInstall == 1
        Push 1
        Return
    ${EndIf}
    IfFileExists "$InstallBaseDir\maintenance\install-state.json" fresh_install_base_ready
    FindFirst $0 $1 "$InstallBaseDir\*"
    IfErrors fresh_install_base_ready
    fresh_install_base_scan:
        StrCmp $1 "." fresh_install_base_next
        StrCmp $1 ".." fresh_install_base_next
        StrCmp $1 "maintenance" fresh_install_base_next
        StrCmp $1 "${RUNTIME_MARKER}" fresh_install_base_next
        StrCmp $1 "${RUNTIME_TEMP}" fresh_install_base_next
        StrCmp $1 "${SYSTEM_IME_UPDATE_MARKER}" fresh_install_base_next
        StrCmp $1 "${SYSTEM_IME_REMOVE_MARKER}" fresh_install_base_next
        IfFileExists "$InstallBaseDir\$1\install-manifest.json" fresh_install_base_next
        FindClose $0
        StrCpy $FailureMessage \
            "$(L_083)"
        Push 0
        Return
    fresh_install_base_next:
        ClearErrors
        FindNext $0 $1
        IfErrors fresh_install_base_empty
        Goto fresh_install_base_scan
    fresh_install_base_empty:
        FindClose $0
    fresh_install_base_ready:
    Push 1
FunctionEnd

Function SecureInstallBase
    nsExec::Exec \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" secure-install-root "$InstallBaseDir"'
    Pop $0
    StrCmp $0 "0" 0 secure_install_base_failed
    System::Call 'kernel32::CreateFileW(\
        w "$InstallBaseDir", i 0x80, i 0x3, p 0, i 3, i 0x02200000, p 0) p .r0'
    StrCpy $InstallBaseHandle $0
    IntCmp $InstallBaseHandle -1 secure_install_base_failed
    nsExec::Exec \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" validate-install-directory "$StageDir"'
    Pop $0
    StrCmp $0 "0" 0 secure_install_base_failed
    nsExec::Exec \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" validate-install-directory "$INSTDIR"'
    Pop $0
    StrCmp $0 "0" secure_install_base_done
    secure_install_base_failed:
    StrCpy $FailureMessage "$(L_084)"
    Push 0
    Return
    secure_install_base_done:
    Push 1
FunctionEnd

Function PrepareInstallTarget
    ${If} $MultiVersionInstall == 1
        StrCpy $ActiveServerDir "$PreviousInstallDir"
        StrCpy $StateInstallDir "$PreviousInstallDir"
        StrCpy $INSTDIR $InstallTargetDir
    ${Else}
        ${If} $InstallTargetPrepared == 0
            StrCpy $InstallBaseDir "$INSTDIR"
            StrCpy $InstallTargetDir "$InstallBaseDir\${VERSION}"
            StrCpy $InstallTargetPrepared 1
        ${EndIf}
        StrCpy $ActiveServerDir "$INSTDIR"
        StrCpy $StateInstallDir "$INSTDIR"
        StrCpy $INSTDIR "$InstallTargetDir"
    ${EndIf}
FunctionEnd

Function PrepareInstallLifecycle
    StrCpy $LifecycleActiveArg "-"
    StrCmp $RegisteredInstallDir "" +2
        StrCpy $LifecycleActiveArg "$RegisteredInstallDir"
    Delete "$LifecycleResultPath"
    nsExec::ExecToStack \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" lifecycle-prepare "$InstallBaseDir" \
        "$LifecycleActiveArg" "${VERSION}" "$LifecycleResultPath"'
    Pop $0
    Pop $1
    StrCmp $0 "0" lifecycle_prepare_read
        StrCpy $FailureMessage "$(L_085)"
        Push 0
        Return
    lifecycle_prepare_read:
    ClearErrors
    ReadINIStr $InstallTargetDir "$LifecycleResultPath" "lifecycle" "target"
    ReadINIStr $LifecycleScheduled "$LifecycleResultPath" "lifecycle" "scheduled"
    IfErrors lifecycle_prepare_failed
    StrCmp $InstallTargetDir "" lifecycle_prepare_failed
    StrCmp $LifecycleScheduled "0" +2
        SetRebootFlag true
    StrCpy $INSTDIR "$InstallTargetDir"
    StrCpy $InstallTargetPrepared 1
    Push 1
    Return
    lifecycle_prepare_failed:
    StrCpy $FailureMessage "$(L_086)"
    Push 0
FunctionEnd

Function LoadPreparedInstallTarget
    Delete "$LifecycleResultPath"
    nsExec::ExecToStack \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" lifecycle-prepared-target \
        "$InstallBaseDir" "$LifecycleResultPath"'
    Pop $0
    Pop $1
    StrCmp $0 "0" lifecycle_prepared_target_read
        StrCpy $FailureMessage "$(L_087)"
        Push 0
        Return
    lifecycle_prepared_target_read:
    ClearErrors
    ReadINIStr $2 "$LifecycleResultPath" "lifecycle" "target"
    IfErrors lifecycle_prepared_target_failed
    StrCmp $2 "" lifecycle_prepared_target_done
    IfFileExists "$2\${TRANSACTION_MARKER}" 0 lifecycle_prepared_target_done
        StrCpy $InstallTargetDir "$2"
        StrCpy $INSTDIR "$2"
        Call SetTransactionPaths
    lifecycle_prepared_target_done:
    Push 1
    Return
    lifecycle_prepared_target_failed:
    StrCpy $FailureMessage "$(L_088)"
    Push 0
FunctionEnd

Function CommitInstallLifecycle
    StrCpy $LifecycleActiveArg "-"
    StrCmp $PreviousInstallDir "" +2
        StrCpy $LifecycleActiveArg "$PreviousInstallDir"
    nsExec::Exec \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" lifecycle-commit "$InstallBaseDir" \
        "$INSTDIR" "$LifecycleActiveArg"'
    Pop $0
    StrCmp $0 "0" lifecycle_commit_done
        StrCpy $FailureMessage "$(L_089)"
        Push 0
        Return
    lifecycle_commit_done:
    Push 1
FunctionEnd

Function CollectInstallGarbage
    Delete "$LifecycleResultPath"
    nsExec::ExecToStack \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" lifecycle-gc \
        "$InstallBaseDir" "$LifecycleResultPath"'
    Pop $0
    Pop $1
    StrCmp $0 "0" lifecycle_gc_read
        DetailPrint "$(L_090)"
        Return
    lifecycle_gc_read:
    ClearErrors
    ReadINIStr $LifecycleScheduled "$LifecycleResultPath" "lifecycle" "scheduled"
    IfErrors lifecycle_gc_done
    StrCmp $LifecycleScheduled "0" lifecycle_gc_done
        SetRebootFlag true
    lifecycle_gc_done:
FunctionEnd

Function un.CommitInstallLifecycle
    StrCpy $LifecycleRemaining -1
    StrCpy $LifecycleUnknown 0
    Delete "$LifecycleResultPath"
    nsExec::ExecToStack \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" lifecycle-uninstall "$InstallBaseDir" \
        "$INSTDIR" "$LifecycleResultPath"'
    Pop $0
    Pop $1
    StrCmp $0 "0" un_lifecycle_commit_read
        DetailPrint "$(L_091)"
        Push 0
        Return
    un_lifecycle_commit_read:
    ClearErrors
    ReadINIStr $LifecycleScheduled "$LifecycleResultPath" "lifecycle" "scheduled"
    ReadINIStr $LifecycleRemaining "$LifecycleResultPath" "lifecycle" "remaining"
    ReadINIStr $LifecycleUnknown "$LifecycleResultPath" "lifecycle" "unknown"
    IfErrors un_lifecycle_commit_failed
    StrCmp $LifecycleRemaining "0" +2
        StrCpy $UninstallCleanupWarning 1
    StrCmp $LifecycleScheduled "0" un_lifecycle_commit_done
        SetRebootFlag true
    un_lifecycle_commit_done:
    Push 1
    Return
    un_lifecycle_commit_failed:
    DetailPrint "$(L_092)"
    Push 0
FunctionEnd

Function un.ValidateInstallLifecycle
    nsExec::Exec \
        '"$PLUGINSDIR\zhiyi-installer-helper.exe" lifecycle-validate-uninstall \
        "$InstallBaseDir" "$INSTDIR"'
    Pop $0
    StrCmp $0 "0" un_lifecycle_validate_done
        StrCpy $FailureMessage \
            "$(L_093)"
        Push 0
        Return
    un_lifecycle_validate_done:
    Push 1
FunctionEnd
