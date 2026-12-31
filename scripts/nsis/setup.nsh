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

; The user data folder and its config, chosen as zhiyi-server chooses them (docs\path-resolution.md):
; <chosen folder>\zhiyi when a data folder is chosen in Settings and exists, else $PROFILE\zhiyi.
; $FirstInstall is 1 when there is no user config yet.
Function LoadUserConfigPath
    StrCpy $UserDataDir "$PROFILE\zhiyi"
    ClearErrors
    ReadRegStr $0 HKCU "Software\ZhiyiIME" "DataDirectory"
    ${If} $0 != ""
    ${AndIf} ${FileExists} "$0\*.*"
        StrCpy $UserDataDir "$0\zhiyi"
    ${EndIf}
    StrCpy $UserConfigPath "$UserDataDir\default.json"
    StrCpy $FirstInstall 1
    ${If} ${FileExists} "$UserConfigPath"
        StrCpy $FirstInstall 0
    ${EndIf}
FunctionEnd

; A new user gets the full default config before the helper changes it (set-ui-language,
; set-privacy): a config with only those keys would make zhiyi-server take the user for an
; earlier one (settle_first_settings; the old punctuation and width keys, Config::load_user). An
; existing config is kept.
Function CopyDefaultUserConfig
    CreateDirectory "$UserDataDir"
    ${IfNot} ${FileExists} "$UserConfigPath"
        CopyFiles /SILENT /FILESONLY "$INSTDIR\data\default.json" "$UserDataDir"
    ${EndIf}
FunctionEnd

; Language dialog: Simplified Chinese, Traditional Chinese, English. Preselected by the helper's
; get-installer-language: the settings language (ui.language in the user config, so an upgrade
; keeps it), else the Windows UI language (Taiwan, Hong Kong, Macau: Traditional; other Chinese:
; Simplified; anything else: English). Silent installs skip the dialog.
Function ChooseInstallerLanguage
    InitPluginsDir
    SetOutPath "$PLUGINSDIR"
    File /oname=zhiyi-installer-helper.exe "zhiyi-installer-helper.exe"
    nsExec::ExecToStack '"$PLUGINSDIR\zhiyi-installer-helper.exe" get-installer-language "$UserConfigPath"'
    Pop $0
    Pop $1
    ${If} $0 == "0"
        ${If} $1 == "zh-CN"
            StrCpy $LANGUAGE ${LANG_SIMPCHINESE}
        ${ElseIf} $1 == "zh-TW"
            StrCpy $LANGUAGE ${LANG_TRADCHINESE}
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
; chose them before; silent installs keep the current answers. The page's third box is on its
; own: the Profile page's statistics (issue #78, profile.enabled), checked unless turned off.
Function LoadExperienceProgram
    StrCpy $ExperienceProgram ${BST_UNCHECKED}
    StrCpy $CollectInput ${BST_UNCHECKED}
    StrCpy $ProfileStats ${BST_CHECKED}
    nsExec::ExecToStack '"$PLUGINSDIR\zhiyi-installer-helper.exe" get-profile "$UserConfigPath"'
    Pop $0
    Pop $1
    ${If} $0 == "0"
    ${AndIf} $1 == "off"
        StrCpy $ProfileStats ${BST_UNCHECKED}
    ${EndIf}
    nsExec::ExecToStack '"$PLUGINSDIR\zhiyi-installer-helper.exe" get-privacy "$UserConfigPath"'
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
    ${NSD_CreateLabel} 12u 13u -22u 18u "$(L_111)"
    Pop $0
    ${NSD_CreateCheckbox} 0u 34u -10u 12u "$(L_115)"
    Pop $CollectInputCheckbox
    ${NSD_SetState} $CollectInputCheckbox $CollectInput
    ${NSD_OnClick} $CollectInputCheckbox CollectInputCheckboxClick
    ${NSD_CreateLabel} 12u 47u -22u 18u "$(L_112)"
    Pop $0
    ${NSD_CreateCheckbox} 0u 68u -10u 12u "$(L_176)"
    Pop $ProfileStatsCheckbox
    ${NSD_SetState} $ProfileStatsCheckbox $ProfileStats
    ${NSD_CreateLabel} 12u 81u -22u 18u "$(L_177)"
    Pop $0
    ${NSD_CreateLabel} 0u 102u -10u 18u "$(L_114)"
    Pop $0
    ; The full list of what each tier records (docs on GitHub, in the setup language).
    ${NSD_CreateLink} 0u 124u -10u 12u "$(L_117)"
    Pop $0
    ${NSD_OnClick} $0 OpenPrivacyDocument
    nsDialogs::Show
FunctionEnd

; Model plugins (docs\model-plugins.md): off by default. Nothing is chosen here;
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
    ${NSD_GetState} $ProfileStatsCheckbox $ProfileStats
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
    nsExec::Exec '"$PLUGINSDIR\zhiyi-installer-helper.exe" set-privacy "$UserConfigPath" $0 $2'
    Pop $1
    ${If} $1 != "0"
        DetailPrint "Experience program settings not changed ($1)"
    ${EndIf}
    StrCpy $0 "off"
    ${If} $ProfileStats == ${BST_CHECKED}
        StrCpy $0 "on"
    ${EndIf}
    nsExec::Exec '"$PLUGINSDIR\zhiyi-installer-helper.exe" set-profile "$UserConfigPath" $0'
    Pop $1
    ${If} $1 != "0"
        DetailPrint "Profile statistics setting not changed ($1)"
    ${EndIf}
FunctionEnd

; Languages and input methods (issue #62, docs\installation.md, DESIGN §7): two pages on a first
; install only (no user config yet), written with the helper's set-languages before the server
; starts. The preselection follows the language chosen for the setup (get-language-defaults):
; Traditional Chinese -> Traditional (pinyin) + English, Traditional first; else Simplified (full
; pinyin, Wubi, shuangpin) + English = today's setup. A language not ticked keeps its methods
; ticked (Simplified's three, Traditional's pinyin). Traditional's 字形 default follows the Windows
; region. Silent installs write the preselection with every quick setup item at its default.
Function LoadLanguageDefaults
    StrCpy $0 "en-US"
    ${If} $LANGUAGE == ${LANG_SIMPCHINESE}
        StrCpy $0 "zh-CN"
    ${ElseIf} $LANGUAGE == ${LANG_TRADCHINESE}
        StrCpy $0 "zh-TW"
    ${EndIf}
    StrCpy $HantFirst 0
    StrCpy $AutoVariant "generic"
    nsExec::ExecToStack '"$PLUGINSDIR\zhiyi-installer-helper.exe" get-language-defaults $0'
    Pop $1
    Pop $2
    ${If} $1 == "0"
        StrCpy $3 $2 4
        ${If} $3 == "hant"
            StrCpy $HantFirst 1
        ${EndIf}
        StrCpy $3 $2 "" 5
        ${If} $3 == "tw"
        ${OrIf} $3 == "hk"
            StrCpy $AutoVariant $3
        ${EndIf}
    ${EndIf}
    StrCpy $LangHans ${BST_CHECKED}
    StrCpy $LangHant ${BST_UNCHECKED}
    ${If} $HantFirst == 1
        StrCpy $LangHans ${BST_UNCHECKED}
        StrCpy $LangHant ${BST_CHECKED}
    ${EndIf}
    StrCpy $LangEn ${BST_CHECKED}
    StrCpy $MethodFull ${BST_CHECKED}
    StrCpy $MethodShuangpin ${BST_CHECKED}
    StrCpy $MethodWubi ${BST_CHECKED}
    StrCpy $MethodHantFull ${BST_CHECKED}
    StrCpy $MethodHantShuangpin ${BST_UNCHECKED}
    StrCpy $MethodZhuyin ${BST_UNCHECKED}
    StrCpy $MethodJyutping ${BST_UNCHECKED}
    StrCpy $MethodWords ${BST_CHECKED}
    StrCpy $MethodLetters ${BST_CHECKED}
    ; The quick setup: the defaults of the settings (list positions, see ApplyLanguages).
    StrCpy $SetupHansSp 0
    StrCpy $SetupHansFuzzy 0
    StrCpy $SetupHantVariant 0
    ${If} $AutoVariant == "tw"
        StrCpy $SetupHantVariant 1
    ${ElseIf} $AutoVariant == "hk"
        StrCpy $SetupHantVariant 2
    ${EndIf}
    StrCpy $SetupHantPunct 0
    StrCpy $SetupHantSp 0
    StrCpy $SetupZhuyinLayout 0
    StrCpy $SetupJyutping ${BST_UNCHECKED}
    StrCpy $SetupEnCorrection ${BST_CHECKED}
    StrCpy $SetupEnAutoSpace ${BST_CHECKED}
FunctionEnd

; One language's row at $R1 (dialog units): the language, its methods underneath.
Function CreateHansRow
    ${NSD_CreateCheckbox} 0u $R1u -10u 12u "$(L_126)"
    Pop $LangHansCheckbox
    IntOp $R2 $R1 + 12
    ${NSD_CreateCheckbox} 12u $R2u 70u 12u "$(L_127)"
    Pop $MethodFullCheckbox
    ${NSD_CreateCheckbox} 86u $R2u 70u 12u "$(L_128)"
    Pop $MethodShuangpinCheckbox
    ${NSD_CreateCheckbox} 160u $R2u 70u 12u "$(L_129)"
    Pop $MethodWubiCheckbox
FunctionEnd

Function CreateEnRow
    ${NSD_CreateCheckbox} 0u $R1u -10u 12u "$(L_130)"
    Pop $LangEnCheckbox
    IntOp $R2 $R1 + 12
    ${NSD_CreateCheckbox} 12u $R2u 70u 12u "$(L_131)"
    Pop $MethodWordsCheckbox
    ${NSD_CreateCheckbox} 86u $R2u 70u 12u "$(L_132)"
    Pop $MethodLettersCheckbox
FunctionEnd

!ifdef HANT_PACK_MB
Var HantArchive
Var HantBrowse
Var HantPrevious
Var HantPolicy
Var HantExplicit
Function BrowseHantArchive
    nsDialogs::SelectFileDialog open "" "ZIP (*.zip)|*.zip"
    Pop $0
    StrCmp $0 "" cancelled
    StrCmp $0 error cancelled
    StrCpy $HantArchive $0
    Push 1
    Return
    cancelled:
    Push 0
FunctionEnd

Function PickHantArchive
    Pop $0
    Call BrowseHantArchive
    Pop $0
    StrCmp $0 "1" 0 done
    ${NSD_Check} $LangHantCheckbox
    ${NSD_SetText} $HantBrowse "$(L_183)"
    Call UpdateLanguagePage
    done:
FunctionEnd

Function PrepareHantPack
    StrCpy $HantPrevious $PreviousInstallDir
    StrCpy $HantPolicy "auto"
    ${If} $FirstInstall == 1
    ${AndIf} $UpdateMode != 1
    ${AndIf} $LangHant == ${BST_CHECKED}
        StrCpy $HantPolicy "required"
    ${ElseIf} $HantExplicit == 1
        StrCpy $HantPolicy "required"
    ${EndIf}
    ClearErrors
    SetOutPath "$InstallBaseDir\maintenance"
    File /oname=setup-hant.lock.json "data\hant-pack.lock.json"
    IfErrors lock_failed
    SetOutPath "$PLUGINSDIR"
    retry:
    DetailPrint "$(L_184)"
    nsExec::Exec '"$PLUGINSDIR\zhiyi-installer-helper.exe" --prepare-hant "$InstallBaseDir" "$HantPolicy" "$HantArchive" "$UserConfigPath" "$EXEDIR\."'
    Pop $0
    StrCmp $0 "0" success
    StrCpy $FailureMessage "$(L_185)"
    IfSilent cancel
    MessageBox MB_YESNOCANCEL|MB_ICONEXCLAMATION "$(L_186)" IDYES retry IDNO pick
    Goto cancel
    pick:
    Call BrowseHantArchive
    Pop $0
    StrCmp $0 "1" retry cancel
    lock_failed:
    StrCpy $FailureMessage "$(L_185)"
    cancel:
    Delete "$InstallBaseDir\maintenance\setup-hant.lock.json"
    Push 0
    Return
    success:
    Delete "$InstallBaseDir\maintenance\setup-hant.lock.json"
    Push 1
FunctionEnd
!endif

Function CreateHantRow
    ${NSD_CreateCheckbox} 0u $R1u -10u 12u "$(L_137)"
    Pop $LangHantCheckbox
    IntOp $R2 $R1 + 12
    ${NSD_CreateCheckbox} 12u $R2u 60u 12u "$(L_138)"
    Pop $MethodHantFullCheckbox
    ${NSD_CreateCheckbox} 76u $R2u 60u 12u "$(L_128)"
    Pop $MethodHantShuangpinCheckbox
    ${NSD_CreateCheckbox} 140u $R2u 60u 12u "$(L_139)"
    Pop $MethodZhuyinCheckbox
    ${NSD_CreateCheckbox} 204u $R2u 60u 12u "$(L_140)"
    Pop $MethodJyutpingCheckbox
FunctionEnd

Function LanguagePage
    ${If} $UpdateMode == 1
    ${OrIf} $FirstInstall != 1
        Abort
    ${EndIf}
    !insertmacro MUI_HEADER_TEXT "$(L_123)" "$(L_124)"
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == error
        Abort
    ${EndIf}
    ${NSD_CreateLabel} 0u 0u -10u 20u "$(L_125)"
    Pop $0
    ; The rows in the order of the languages: Traditional, English, Simplified when the setup
    ; speaks Traditional Chinese; else Simplified, English, Traditional.
    ${If} $HantFirst == 1
        StrCpy $R1 24
        Call CreateHantRow
        StrCpy $R1 50
        Call CreateEnRow
        StrCpy $R1 76
        Call CreateHansRow
    ${Else}
        StrCpy $R1 24
        Call CreateHansRow
        StrCpy $R1 50
        Call CreateEnRow
        StrCpy $R1 76
        Call CreateHantRow
    ${EndIf}
    !ifdef HANT_PACK_MB
        ${NSD_CreateLabel} 0u 104u 205u 12u "$(L_181)"
        Pop $0
        ${NSD_CreateButton} 210u 102u 88u 15u "$(L_182)"
        Pop $HantBrowse
        ${NSD_OnClick} $HantBrowse PickHantArchive
        ${If} $HantArchive != "-"
            ${NSD_SetText} $HantBrowse "$(L_183)"
        ${EndIf}
    !else
        ${NSD_CreateLabel} 0u 104u -10u 12u "$(L_133)"
        Pop $0
    !endif
    ${NSD_CreateLabel} 0u 118u -10u 12u ""
    Pop $LanguageError
    SetCtlColors $LanguageError 0xC00000 transparent
    ${NSD_SetState} $LangHansCheckbox $LangHans
    ${NSD_SetState} $MethodFullCheckbox $MethodFull
    ${NSD_SetState} $MethodShuangpinCheckbox $MethodShuangpin
    ${NSD_SetState} $MethodWubiCheckbox $MethodWubi
    ${NSD_SetState} $LangEnCheckbox $LangEn
    ${NSD_SetState} $MethodWordsCheckbox $MethodWords
    ${NSD_SetState} $MethodLettersCheckbox $MethodLetters
    ${NSD_SetState} $LangHantCheckbox $LangHant
    ${NSD_SetState} $MethodHantFullCheckbox $MethodHantFull
    ${NSD_SetState} $MethodHantShuangpinCheckbox $MethodHantShuangpin
    ${NSD_SetState} $MethodZhuyinCheckbox $MethodZhuyin
    ${NSD_SetState} $MethodJyutpingCheckbox $MethodJyutping
    ${NSD_OnClick} $LangHansCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodFullCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodShuangpinCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodWubiCheckbox LanguagePageClick
    ${NSD_OnClick} $LangEnCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodWordsCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodLettersCheckbox LanguagePageClick
    ${NSD_OnClick} $LangHantCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodHantFullCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodHantShuangpinCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodZhuyinCheckbox LanguagePageClick
    ${NSD_OnClick} $MethodJyutpingCheckbox LanguagePageClick
    ${NSD_OnBack} LanguagePageBack
    Call UpdateLanguagePage
    nsDialogs::Show
FunctionEnd

Function LanguagePageClick
    Pop $0
    Call UpdateLanguagePage
FunctionEnd

; Reads the boxes: an unticked language greys its methods; the first problem shows in red and
; greys "Next" (at least one language, and a method for each ticked one).
Function UpdateLanguagePage
    ${NSD_GetState} $LangHansCheckbox $LangHans
    ${NSD_GetState} $MethodFullCheckbox $MethodFull
    ${NSD_GetState} $MethodShuangpinCheckbox $MethodShuangpin
    ${NSD_GetState} $MethodWubiCheckbox $MethodWubi
    ${NSD_GetState} $LangEnCheckbox $LangEn
    ${NSD_GetState} $MethodWordsCheckbox $MethodWords
    ${NSD_GetState} $MethodLettersCheckbox $MethodLetters
    ${NSD_GetState} $LangHantCheckbox $LangHant
    ${NSD_GetState} $MethodHantFullCheckbox $MethodHantFull
    ${NSD_GetState} $MethodHantShuangpinCheckbox $MethodHantShuangpin
    ${NSD_GetState} $MethodZhuyinCheckbox $MethodZhuyin
    ${NSD_GetState} $MethodJyutpingCheckbox $MethodJyutping
    StrCpy $1 1
    ${If} $LangHans != ${BST_CHECKED}
        StrCpy $1 0
    ${EndIf}
    EnableWindow $MethodFullCheckbox $1
    EnableWindow $MethodShuangpinCheckbox $1
    EnableWindow $MethodWubiCheckbox $1
    StrCpy $1 1
    ${If} $LangEn != ${BST_CHECKED}
        StrCpy $1 0
    ${EndIf}
    EnableWindow $MethodWordsCheckbox $1
    EnableWindow $MethodLettersCheckbox $1
    StrCpy $1 1
    ${If} $LangHant != ${BST_CHECKED}
        StrCpy $1 0
    ${EndIf}
    EnableWindow $MethodHantFullCheckbox $1
    EnableWindow $MethodHantShuangpinCheckbox $1
    EnableWindow $MethodZhuyinCheckbox $1
    EnableWindow $MethodJyutpingCheckbox $1
    Call LanguageChoiceError
    ${NSD_SetText} $LanguageError $0
    StrCpy $1 1
    ${If} $0 != ""
        StrCpy $1 0
    ${EndIf}
    GetDlgItem $2 $HWNDPARENT 1
    EnableWindow $2 $1
FunctionEnd

; $0: what is wrong with the choice, empty when nothing.
Function LanguageChoiceError
    StrCpy $0 ""
    ${If} $LangHans != ${BST_CHECKED}
    ${AndIf} $LangEn != ${BST_CHECKED}
    ${AndIf} $LangHant != ${BST_CHECKED}
        StrCpy $0 "$(L_134)"
    ${ElseIf} $LangHans == ${BST_CHECKED}
    ${AndIf} $MethodFull != ${BST_CHECKED}
    ${AndIf} $MethodShuangpin != ${BST_CHECKED}
    ${AndIf} $MethodWubi != ${BST_CHECKED}
        StrCpy $0 "$(L_135)"
    ${ElseIf} $LangHant == ${BST_CHECKED}
    ${AndIf} $MethodHantFull != ${BST_CHECKED}
    ${AndIf} $MethodHantShuangpin != ${BST_CHECKED}
    ${AndIf} $MethodZhuyin != ${BST_CHECKED}
    ${AndIf} $MethodJyutping != ${BST_CHECKED}
        StrCpy $0 "$(L_141)"
    ${ElseIf} $LangEn == ${BST_CHECKED}
    ${AndIf} $MethodWords != ${BST_CHECKED}
    ${AndIf} $MethodLetters != ${BST_CHECKED}
        StrCpy $0 "$(L_136)"
    ${EndIf}
FunctionEnd

; "Back" with a problem on the page: the other pages get their "Next" back.
Function LanguagePageBack
    GetDlgItem $0 $HWNDPARENT 1
    EnableWindow $0 1
FunctionEnd

; Enter on the page still leaves through here: stays while something is wrong.
Function LanguagePageLeave
    Call UpdateLanguagePage
    ${If} $0 != ""
        Abort
    ${EndIf}
FunctionEnd

; Quick setup (DESIGN §7.4): a few settings for each ticked language, a group per language in the
; order of the languages; an item only for a ticked method. No group at all: the page is skipped.
; The values stay in the Setup* variables (list positions or checkbox states) when the user goes
; back; ApplyLanguages writes only the ones changed from the defaults.

; $0: 1 when the Simplified / Traditional / English group has an item.
Function HasHansSetup
    StrCpy $0 0
    ${If} $LangHans == ${BST_CHECKED}
        ${If} $MethodFull == ${BST_CHECKED}
        ${OrIf} $MethodShuangpin == ${BST_CHECKED}
            StrCpy $0 1
        ${EndIf}
    ${EndIf}
FunctionEnd

Function HasEnSetup
    StrCpy $0 0
    ${If} $LangEn == ${BST_CHECKED}
    ${AndIf} $MethodWords == ${BST_CHECKED}
        StrCpy $0 1
    ${EndIf}
FunctionEnd

; Starts a group named $R0 on a new line.
Function SetupGroup
    ${If} $SetupColumn == 1
        IntOp $SetupY $SetupY + 14
        StrCpy $SetupColumn 0
    ${EndIf}
    StrCpy $R5 $SetupY
    ${NSD_CreateLabel} 0u $R5u -10u 10u "$R0"
    Pop $R0
    IntOp $SetupY $SetupY + 11
FunctionEnd

; The next of two places in a line: $R5 its top, $R6 the label's left, $R7 the control's left.
Function SetupSlot
    StrCpy $R5 $SetupY
    ${If} $SetupColumn == 0
        StrCpy $R6 8
        StrCpy $R7 70
        StrCpy $SetupColumn 1
    ${Else}
        StrCpy $R6 152
        StrCpy $R7 214
        StrCpy $SetupColumn 0
        IntOp $SetupY $SetupY + 14
    ${EndIf}
FunctionEnd

; A label $R0 and a drop-down list in the next place; the list's handle in $R1.
Function SetupDropList
    Call SetupSlot
    IntOp $R4 $R5 + 2
    ${NSD_CreateLabel} $R6u $R4u 60u 10u "$R0"
    Pop $R4
    ${NSD_CreateDropList} $R7u $R5u 78u 80u ""
    Pop $R1
    SendMessage $R1 ${CB_SETDROPPEDWIDTH} 200 0
FunctionEnd

; A checkbox $R0 in the next place; its handle in $R1.
Function SetupCheckbox
    Call SetupSlot
    ${NSD_CreateCheckbox} $R6u $R5u 140u 12u "$R0"
    Pop $R1
FunctionEnd

!macro SetupShuangpinSchemes LIST
    ${NSD_CB_AddString} ${LIST} "$(L_154)"
    ${NSD_CB_AddString} ${LIST} "$(L_155)"
    ${NSD_CB_AddString} ${LIST} "$(L_156)"
    ${NSD_CB_AddString} ${LIST} "$(L_157)"
    ${NSD_CB_AddString} ${LIST} "$(L_158)"
    ${NSD_CB_AddString} ${LIST} "$(L_159)"
!macroend

Function CreateHansSetup
    Call HasHansSetup
    ${If} $0 == 0
        Return
    ${EndIf}
    StrCpy $R0 "$(L_126)"
    Call SetupGroup
    ${If} $MethodShuangpin == ${BST_CHECKED}
        StrCpy $R0 "$(L_145)"
        Call SetupDropList
        StrCpy $SetupHansSpList $R1
        !insertmacro SetupShuangpinSchemes $SetupHansSpList
        ${NSD_CB_SetSelectionIndex} $SetupHansSpList $SetupHansSp
    ${EndIf}
    StrCpy $R0 "$(L_146)"
    Call SetupDropList
    StrCpy $SetupHansFuzzyList $R1
    ${NSD_CB_AddString} $SetupHansFuzzyList "$(L_153)"
    ${NSD_CB_AddString} $SetupHansFuzzyList "$(L_160)"
    ${NSD_CB_AddString} $SetupHansFuzzyList "$(L_161)"
    ${NSD_CB_AddString} $SetupHansFuzzyList "$(L_162)"
    ${NSD_CB_AddString} $SetupHansFuzzyList "$(L_163)"
    ${NSD_CB_AddString} $SetupHansFuzzyList "$(L_164)"
    ${NSD_CB_SetSelectionIndex} $SetupHansFuzzyList $SetupHansFuzzy
FunctionEnd

Function CreateHantSetup
    ${If} $LangHant != ${BST_CHECKED}
        Return
    ${EndIf}
    StrCpy $R0 "$(L_137)"
    Call SetupGroup
    StrCpy $R0 "$(L_147)"
    Call SetupDropList
    StrCpy $SetupHantVariantList $R1
    ${NSD_CB_AddString} $SetupHantVariantList "$(L_165)"
    ${NSD_CB_AddString} $SetupHantVariantList "$(L_166)"
    ${NSD_CB_AddString} $SetupHantVariantList "$(L_167)"
    ${NSD_CB_SetSelectionIndex} $SetupHantVariantList $SetupHantVariant
    StrCpy $R0 "$(L_148)"
    Call SetupDropList
    StrCpy $SetupHantPunctList $R1
    ${NSD_CB_AddString} $SetupHantPunctList "$(L_168)"
    ${NSD_CB_AddString} $SetupHantPunctList "$(L_169)"
    ${NSD_CB_SetSelectionIndex} $SetupHantPunctList $SetupHantPunct
    ${If} $MethodHantShuangpin == ${BST_CHECKED}
        StrCpy $R0 "$(L_145)"
        Call SetupDropList
        StrCpy $SetupHantSpList $R1
        !insertmacro SetupShuangpinSchemes $SetupHantSpList
        ${NSD_CB_SetSelectionIndex} $SetupHantSpList $SetupHantSp
    ${EndIf}
    ${If} $MethodZhuyin == ${BST_CHECKED}
        StrCpy $R0 "$(L_149)"
        Call SetupDropList
        StrCpy $SetupZhuyinList $R1
        ${NSD_CB_AddString} $SetupZhuyinList "$(L_170)"
        ${NSD_CB_AddString} $SetupZhuyinList "$(L_171)"
        ${NSD_CB_AddString} $SetupZhuyinList "$(L_172)"
        ${NSD_CB_AddString} $SetupZhuyinList "$(L_173)"
        ${NSD_CB_AddString} $SetupZhuyinList "$(L_174)"
        ${NSD_CB_AddString} $SetupZhuyinList "$(L_175)"
        ${NSD_CB_SetSelectionIndex} $SetupZhuyinList $SetupZhuyinLayout
    ${EndIf}
    ${If} $MethodJyutping == ${BST_CHECKED}
        StrCpy $R0 "$(L_150)"
        Call SetupCheckbox
        StrCpy $SetupJyutpingCheckbox $R1
        ${NSD_SetState} $SetupJyutpingCheckbox $SetupJyutping
    ${EndIf}
FunctionEnd

Function CreateEnSetup
    Call HasEnSetup
    ${If} $0 == 0
        Return
    ${EndIf}
    StrCpy $R0 "$(L_130)"
    Call SetupGroup
    StrCpy $R0 "$(L_151)"
    Call SetupCheckbox
    StrCpy $SetupEnCorrectionCheckbox $R1
    ${NSD_SetState} $SetupEnCorrectionCheckbox $SetupEnCorrection
    StrCpy $R0 "$(L_152)"
    Call SetupCheckbox
    StrCpy $SetupEnAutoSpaceCheckbox $R1
    ${NSD_SetState} $SetupEnAutoSpaceCheckbox $SetupEnAutoSpace
FunctionEnd

Function LanguageSetupPage
    ${If} $UpdateMode == 1
    ${OrIf} $FirstInstall != 1
        Abort
    ${EndIf}
    Call HasHansSetup
    StrCpy $1 $0
    Call HasEnSetup
    ${If} $1 == 0
    ${AndIf} $0 == 0
    ${AndIf} $LangHant != ${BST_CHECKED}
        Abort
    ${EndIf}
    !insertmacro MUI_HEADER_TEXT "$(L_142)" "$(L_143)"
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == error
        Abort
    ${EndIf}
    ${NSD_CreateLabel} 0u 0u -10u 20u "$(L_144)"
    Pop $0
    ; Handles of this visit only (nsDialogs makes the controls again on every visit).
    StrCpy $SetupHansSpList 0
    StrCpy $SetupHansFuzzyList 0
    StrCpy $SetupHantVariantList 0
    StrCpy $SetupHantPunctList 0
    StrCpy $SetupHantSpList 0
    StrCpy $SetupZhuyinList 0
    StrCpy $SetupJyutpingCheckbox 0
    StrCpy $SetupEnCorrectionCheckbox 0
    StrCpy $SetupEnAutoSpaceCheckbox 0
    StrCpy $SetupY 22
    StrCpy $SetupColumn 0
    ${If} $HantFirst == 1
        Call CreateHantSetup
        Call CreateEnSetup
        Call CreateHansSetup
    ${Else}
        Call CreateHansSetup
        Call CreateEnSetup
        Call CreateHantSetup
    ${EndIf}
    ${NSD_OnBack} SaveLanguageSetup
    nsDialogs::Show
FunctionEnd

; Keeps the values of the controls shown on this visit.
Function SaveLanguageSetup
    ${If} $SetupHansSpList != 0
        ${NSD_CB_GetSelectionIndex} $SetupHansSpList $SetupHansSp
    ${EndIf}
    ${If} $SetupHansFuzzyList != 0
        ${NSD_CB_GetSelectionIndex} $SetupHansFuzzyList $SetupHansFuzzy
    ${EndIf}
    ${If} $SetupHantVariantList != 0
        ${NSD_CB_GetSelectionIndex} $SetupHantVariantList $SetupHantVariant
    ${EndIf}
    ${If} $SetupHantPunctList != 0
        ${NSD_CB_GetSelectionIndex} $SetupHantPunctList $SetupHantPunct
    ${EndIf}
    ${If} $SetupHantSpList != 0
        ${NSD_CB_GetSelectionIndex} $SetupHantSpList $SetupHantSp
    ${EndIf}
    ${If} $SetupZhuyinList != 0
        ${NSD_CB_GetSelectionIndex} $SetupZhuyinList $SetupZhuyinLayout
    ${EndIf}
    ${If} $SetupJyutpingCheckbox != 0
        ${NSD_GetState} $SetupJyutpingCheckbox $SetupJyutping
    ${EndIf}
    ${If} $SetupEnCorrectionCheckbox != 0
        ${NSD_GetState} $SetupEnCorrectionCheckbox $SetupEnCorrection
    ${EndIf}
    ${If} $SetupEnAutoSpaceCheckbox != 0
        ${NSD_GetState} $SetupEnAutoSpaceCheckbox $SetupEnAutoSpace
    ${EndIf}
FunctionEnd

Function LanguageSetupPageLeave
    Call SaveLanguageSetup
FunctionEnd

; Appends ID to the comma-separated list in VAR ("-" = empty) when STATE is checked.
!macro AppendChoiceId VAR STATE ID
    ${If} ${STATE} == ${BST_CHECKED}
        ${If} ${VAR} == "-"
            StrCpy ${VAR} "${ID}"
        ${Else}
            StrCpy ${VAR} "${VAR},${ID}"
        ${EndIf}
    ${EndIf}
!macroend

; Appends " KEY=<the INDEX-th (from 0) word of IDS>" to $5 when INDEX is not 0 (the default).
!macro AppendSetupChoice KEY IDS INDEX
    ${If} ${INDEX} > 0
        IntOp $6 ${INDEX} + 1
        ${WordFind} "${IDS}" " " "+$6" $6
        StrCpy $5 "$5 ${KEY}=$6"
    ${EndIf}
!macroend

!define SETUP_SHUANGPIN_IDS "xiaohe_shuangpin microsoft_shuangpin ziranma_shuangpin sogou_shuangpin shoudao_shuangpin abc_shuangpin"
!define SETUP_FUZZY_IDS "off southwest huguang east mintai guangdong"
!define SETUP_ZHUYIN_IDS "dachen eten eten26 hsu ibm pinyin"

Function ApplyLanguages
    ${If} $UpdateMode == 1
    ${OrIf} $FirstInstall != 1
        Return
    ${EndIf}
    StrCpy $0 "-"
    !insertmacro AppendChoiceId $0 $LangHans "zh_hans"
    !insertmacro AppendChoiceId $0 $LangEn "en"
    !insertmacro AppendChoiceId $0 $LangHant "zh_hant"
    StrCpy $2 "-"
    !insertmacro AppendChoiceId $2 $MethodFull "full"
    !insertmacro AppendChoiceId $2 $MethodWubi "wubi"
    !insertmacro AppendChoiceId $2 $MethodShuangpin "shuangpin"
    StrCpy $3 "-"
    !insertmacro AppendChoiceId $3 $MethodWords "words"
    !insertmacro AppendChoiceId $3 $MethodLetters "letters"
    StrCpy $4 "-"
    !insertmacro AppendChoiceId $4 $MethodHantFull "full"
    !insertmacro AppendChoiceId $4 $MethodHantShuangpin "shuangpin"
    !insertmacro AppendChoiceId $4 $MethodZhuyin "zhuyin"
    !insertmacro AppendChoiceId $4 $MethodJyutping "jyutping"
    ; The order of the languages and Traditional's 字形 default, then the quick setup's changes
    ; (only for a ticked language and method, as the page showed them).
    StrCpy $5 " hant.auto_variant=$AutoVariant"
    ${If} $HantFirst == 1
        StrCpy $5 "$5 order=zh_hant,en,zh_hans"
    ${EndIf}
    ${If} $LangHans == ${BST_CHECKED}
        ${If} $MethodShuangpin == ${BST_CHECKED}
            !insertmacro AppendSetupChoice "hans.sp" "${SETUP_SHUANGPIN_IDS}" $SetupHansSp
        ${EndIf}
        ${If} $MethodFull == ${BST_CHECKED}
        ${OrIf} $MethodShuangpin == ${BST_CHECKED}
            !insertmacro AppendSetupChoice "hans.fuzzy" "${SETUP_FUZZY_IDS}" $SetupHansFuzzy
        ${EndIf}
    ${EndIf}
    ${If} $LangHant == ${BST_CHECKED}
        IntOp $7 $SetupHantVariant + 1
        ${WordFind} "generic tw hk" " " "+$7" $6
        ${If} $6 != $AutoVariant
            StrCpy $5 "$5 hant.variant=$6"
        ${EndIf}
        ${If} $SetupHantPunct == 1
            StrCpy $5 "$5 hant.punct=curly"
        ${EndIf}
        ${If} $MethodHantShuangpin == ${BST_CHECKED}
            !insertmacro AppendSetupChoice "hant.sp" "${SETUP_SHUANGPIN_IDS}" $SetupHantSp
        ${EndIf}
        ${If} $MethodZhuyin == ${BST_CHECKED}
            !insertmacro AppendSetupChoice "zhuyin.layout" "${SETUP_ZHUYIN_IDS}" $SetupZhuyinLayout
        ${EndIf}
        ${If} $MethodJyutping == ${BST_CHECKED}
        ${AndIf} $SetupJyutping == ${BST_CHECKED}
            StrCpy $5 "$5 jyutping.colloquial=on"
        ${EndIf}
    ${EndIf}
    ${If} $LangEn == ${BST_CHECKED}
    ${AndIf} $MethodWords == ${BST_CHECKED}
        ${If} $SetupEnCorrection != ${BST_CHECKED}
            StrCpy $5 "$5 en.correction=off"
        ${EndIf}
        ${If} $SetupEnAutoSpace != ${BST_CHECKED}
            StrCpy $5 "$5 en.auto_space=off"
        ${EndIf}
    ${EndIf}
    nsExec::Exec '"$PLUGINSDIR\zhiyi-installer-helper.exe" set-languages "$UserConfigPath" $0 $2 $3 $4$5'
    Pop $1
    ${If} $1 != "0"
        DetailPrint "Languages and input methods not changed ($1)"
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
    ${ElseIf} $LANGUAGE == ${LANG_TRADCHINESE}
        StrCpy $0 "zh-TW"
    ${EndIf}
    nsExec::Exec '"$PLUGINSDIR\zhiyi-installer-helper.exe" set-ui-language "$UserConfigPath" $0'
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
    !ifdef HANT_PACK_MB
        StrCpy $HantExplicit 0
        ClearErrors
        ${GetOptions} $0 "/HANTFILE=" $HantArchive
        ${If} ${Errors}
            StrCpy $HantArchive "-"
        ${Else}
            StrCpy $HantExplicit 1
            ${If} $HantArchive == ""
            ${OrIf} $HantArchive == "-"
                SetErrorLevel 2
                Abort
            ${EndIf}
        ${EndIf}
    !endif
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
    Call LoadUserConfigPath
    Call ChooseInstallerLanguage
    Call LoadExperienceProgram
    Call LoadLanguageDefaults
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
    StrCpy $UninstallDataLeft ""
    ; The chosen data folder (Settings > Dictionary; the data is in its zhiyi), when there is one.
    StrCpy $UninstallChosenDir ""
    ReadRegStr $UninstallChosenDir HKCU "Software\ZhiyiIME" "DataDirectory"
    ; The same user's local data folder: with "all", $LOCALAPPDATA is C:\ProgramData.
    SetShellVarContext current
    StrCpy $UninstallLocalDataDir ""
    StrCpy $UninstallStoreAppsDir ""
    ${If} $LOCALAPPDATA != ""
        StrCpy $UninstallLocalDataDir "$LOCALAPPDATA\zhiyi"
        StrCpy $UninstallStoreAppsDir "$LOCALAPPDATA\Packages"
    ${EndIf}
    SetShellVarContext all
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
    ${NSD_CreateLabel} 38u 106u -58u 32u "$(L_079)"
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

; An upgrade stays in the installed folder (ValidateInstallDirectory keeps it), so the folder is shown
; read-only with a note, rather than as a choice that would be ignored.
Function DirectoryPageShow
    ${If} $RegisteredInstallDir != ""
        ${NSD_SetText} $mui.DirectoryPage.Text "$(L_178)"
        EnableWindow $mui.DirectoryPage.Directory 0
        EnableWindow $mui.DirectoryPage.DirectoryBrowse 0
    ${EndIf}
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
        StrCmp $1 "zhiyi-mcp.exe" fresh_install_base_next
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
