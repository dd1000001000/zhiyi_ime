; zhiyi-mcp.exe in the install base: the path users give their AI apps, the same after an update
; (docs/settings-mcp.md). An AI app may have it running: then it is moved aside, and Windows deletes
; it at the next restart. Only the new name is queued for that: with the fixed path queued, the
; restart would delete the program of an installation made in between.

; $1: the new name. Sets the error flag when the program cannot be moved.
!macro MoveMcpProgramAside
    System::Call 'kernel32::GetTickCount() i .r1'
    IntFmt $1 "%08x" $1
    StrCpy $1 "$InstallBaseDir\maintenance\zhiyi-mcp-$1.old"
    ClearErrors
    Rename "$InstallBaseDir\zhiyi-mcp.exe" "$1"
!macroend

Function CopyMcpProgram
    System::Call 'kernel32::CopyFileW(\
        w "$INSTDIR\zhiyi-mcp.exe", \
        w "$InstallBaseDir\zhiyi-mcp.exe", \
        i 0) i .r0'
    StrCmp $0 "0" 0 copy_mcp_program_done
    !insertmacro MoveMcpProgramAside
    IfErrors copy_mcp_program_failed
    System::Call 'kernel32::CopyFileW(\
        w "$INSTDIR\zhiyi-mcp.exe", \
        w "$InstallBaseDir\zhiyi-mcp.exe", \
        i 0) i .r0'
    StrCmp $0 "0" copy_mcp_program_put_back
    System::Call 'kernel32::MoveFileExW(\
        w "$1", p 0, i ${MOVEFILE_DELAY_UNTIL_REBOOT}) i .r0'
    copy_mcp_program_done:
    Push 1
    Return

    copy_mcp_program_put_back:
    Rename "$1" "$InstallBaseDir\zhiyi-mcp.exe"
    copy_mcp_program_failed:
    StrCpy $FailureMessage "$(L_179)"
    Push 0
FunctionEnd

Function un.RemoveMcpProgram
    ClearErrors
    Delete "$InstallBaseDir\zhiyi-mcp.exe"
    IfErrors 0 un_remove_mcp_program_done
    !insertmacro MoveMcpProgramAside
    IfErrors un_remove_mcp_program_failed
    Delete /REBOOTOK "$1"
    un_remove_mcp_program_done:
    Push 1
    Return

    un_remove_mcp_program_failed:
    Push 0
FunctionEnd
