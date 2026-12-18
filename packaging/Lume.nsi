# -*- coding: utf-8 -*-
Unicode true
RequestExecutionLevel user
ManifestDPIAware true
SetCompressor /SOLID zlib
CRCCheck force
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "WordFunc.nsh"
!include "x64.nsh"

!ifdef TEST_ROOT
  !define TITLE "微光桌面安装验证"
  !define DISPLAY_NAME "微光桌面安装验证 (Lume)"
  !define HOME "${TEST_ROOT}\Installed"
  !define LINK "${TEST_ROOT}\Programs\微光桌面安装验证 (Lume).lnk"
  !define LEGACY_LINK "${TEST_ROOT}\Programs\微光桌面安装验证.lnk"
  !define KEY "Software\Lume.PackageTest.${TEST_ID}"
  !define RUNKEY "Software\Lume.PackageTest.Startup.${TEST_ID}"
  !define APPPATHKEY "Software\Lume.PackageTest.AppPaths.${TEST_ID}\Lume.exe"
  !define LOCK "Local\Lume.PackageTest.${TEST_ID}"
!else
  !define TITLE "微光桌面"
  !define DISPLAY_NAME "微光桌面 (Lume)"
  !define HOME "$LOCALAPPDATA\Programs\Lume"
  !define LINK "$SMPROGRAMS\微光桌面 (Lume).lnk"
  !define LEGACY_LINK "$SMPROGRAMS\微光桌面.lnk"
  !define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\fangears.Lume"
  !define RUNKEY "Software\Microsoft\Windows\CurrentVersion\Run"
  !define APPPATHKEY "Software\Microsoft\Windows\CurrentVersion\App Paths\Lume.exe"
  !define LOCK "Local\fangears.Lume.Setup"
!endif
!define OWNER "fangears.Lume.1"
!define RUNVALUE "fangears.Lume"

Name "${TITLE}"
OutFile "${OUTPUT}"
InstallDir "${HOME}"
BrandingText "${TITLE}  ${VERSION}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Lume"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "${TITLE}安装程序"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "CompanyName" "fangears"
VIAddVersionKey "LegalCopyright" "Copyright 2026 fangears"

!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_WELCOMEPAGE_TITLE "安装${TITLE} ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "将为当前用户添加开始菜单快捷方式。$\r$\n安装位置为 $INSTDIR$\r$\n$\r$\n首次启动默认启用底部程序坞并隐藏系统任务栏（桌面分区与台前调度默认关闭，可随时在设置中开启）。退出微光后恢复。$\r$\n$\r$\n默认每天联网检查更新，可在“启动与更新”中关闭。$\r$\n$\r$\n更新和卸载都会保留个人设置。"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "${TITLE}已安装"
!define MUI_FINISHPAGE_TEXT "从开始菜单搜索“微光桌面”或“Lume”即可打开。$\r$\n$\r$\n需要卸载时，请在系统设置的应用列表中找到“${DISPLAY_NAME}”。"
!define MUI_FINISHPAGE_RUN "$INSTDIR\Lume.exe"
!define MUI_FINISHPAGE_RUN_TEXT "立即启动${TITLE}"
!insertmacro MUI_PAGE_FINISH
!define MUI_UNCONFIRMPAGE_TEXT_TOP "将移除${TITLE}、开始菜单快捷方式和本安装的登录启动项。个人设置会保留。若微光正在运行，卸载时将自动退出并恢复系统桌面。"
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"

Var Stage
Var OldVersion
Var OldSize
Var InstalledSize
Var MadeLink
Var MadeDir
Var MigratedLegacyLink
Var WroteAppPath

!macro Fail CODE TEXT
    MessageBox MB_ICONSTOP|MB_OK "${TEXT}" /SD IDOK
    SetErrorLevel ${CODE}
    Abort
!macroend

!macro OpenSession
    SetShellVarContext current
    SetRegView 64
    ; 句柄随本次进程结束释放，避免安装和卸载交错替换相同文件。
    System::Call 'kernel32::CreateMutexW(p 0, i 0, w "${LOCK}") p.r0 ?e'
    Pop $1
    ${If} $0 == 0
    ${OrIf} $1 == 183
        !insertmacro Fail 15 "请等待另一个微光桌面安装或卸载程序结束。"
    ${EndIf}
!macroend

Function .onInit
    ${IfNot} ${RunningX64}
        !insertmacro Fail 10 "请在 64 位系统上安装微光桌面。"
    ${EndIf}
    !insertmacro OpenSession
    ; 固定到当前用户的安装位置，不接受命令行传入的其他目录。
    StrCpy $INSTDIR "${HOME}"
FunctionEnd

Function un.onInit
    !insertmacro OpenSession
    ReadRegStr $0 HKCU "${KEY}" "Owner"
    ReadRegStr $1 HKCU "${KEY}" "InstallLocation"
    ${If} $0 != "${OWNER}"
    ${OrIf} $INSTDIR != "${HOME}"
    ${OrIf} $INSTDIR != $1
        !insertmacro Fail 11 "未找到匹配的微光桌面安装记录，没有移除任何文件。"
    ${EndIf}
FunctionEnd

; 通过系统提供的 SHA-256（安全散列）核对文件，避免覆盖或删除用户替换的同名文件。
; 使用只读文件映射，成功时将十六进制摘要返回到 $0。
!macro DefineDigest PREFIX
Function ${PREFIX}Digest
    ClearErrors
    FileOpen $1 "$0" r
    StrCpy $0 ""
    IfErrors done
    System::Call 'kernel32::GetFileSize(p r1, *i .r7) i.r2'
    ${If} $7 != 0
    ${OrIf} $2 <= 0
        StrCpy $0 "unmanaged"
        Goto close
    ${EndIf}
    System::Call 'kernel32::CreateFileMappingW(p r1, p 0, i 2, i 0, i 0, p 0) p.r3'
    StrCmp $3 0 close
    System::Call 'kernel32::MapViewOfFile(p r3, i 4, i 0, i 0, p 0) p.r4'
    StrCmp $4 0 unmap
    System::Alloc 32
    Pop $5
    StrCmp $5 0 release
    System::Call 'bcrypt::BCryptHash(p 0x41, p 0, i 0, p r4, i r2, p r5, i 32) i.r6'
    ${If} $6 == 0
        System::Call 'crypt32::CryptBinaryToStringW(p r5, i 32, i 0x4000000C, w .r0, *i 65) i.r6'
        StrCmp $6 0 0 +2
        StrCpy $0 ""
    ${EndIf}
    System::Free $5
release:
    System::Call 'kernel32::UnmapViewOfFile(p r4)'
unmap:
    System::Call 'kernel32::CloseHandle(p r3)'
close:
    FileClose $1
done:
FunctionEnd
!macroend
!insertmacro DefineDigest ""
!insertmacro DefineDigest "un."

!macro CheckFile PATH NAME
    ${If} ${FileExists} "${PATH}"
        StrCmp $OldVersion "" foreign
        StrCpy $0 "${PATH}"
        Call Digest
        StrCmp $0 "" busy
        ReadRegStr $1 HKCU "${KEY}" "File.${NAME}"
        StrCmp $0 $1 0 foreign
    ${EndIf}
!macroend

!macro Remember PATH NAME
    StrCpy $0 "${PATH}"
    Call Digest
    StrLen $1 $0
    StrCmp $1 64 0 registerFailed
    WriteRegStr HKCU "${KEY}" "File.${NAME}" "$0"
    IfErrors registerFailed
!macroend

!macro MoveFile NAME
    ${If} ${FileExists} "$INSTDIR\${NAME}"
        Rename "$INSTDIR\${NAME}" "$Stage\old-${NAME}"
        IfErrors rollback
    ${EndIf}
    Rename "$Stage\${NAME}" "$INSTDIR\${NAME}"
    IfErrors rollback
!macroend

!macro UndoMove NAME
    ${IfNot} ${FileExists} "$Stage\${NAME}"
        Delete "$INSTDIR\${NAME}"
    ${EndIf}
    ${If} ${FileExists} "$Stage\old-${NAME}"
        Rename "$Stage\old-${NAME}" "$INSTDIR\${NAME}"
    ${EndIf}
!macroend

; 仅通知与当前安装路径完全一致的运行中微光实例优雅退出，不影响其他目录的便携版副本。
!macro DefineCloseRunning PREFIX
Function ${PREFIX}CloseRunning
closeLoop:
    System::Call 'user32::FindWindowW(w "Lume.Desktop.Board.1", p 0) p.r0'
    StrCmp $0 0 closeDone
    System::Call 'user32::GetWindowThreadProcessId(p r0, *i .r1) i.r2'
    StrCmp $1 0 closeDone
    ; PROCESS_QUERY_LIMITED_INFORMATION (0x1000) | SYNCHRONIZE (0x100000) = 0x101000
    System::Call 'kernel32::OpenProcess(i 0x101000, i 0, i r1) p.r3'
    StrCmp $3 0 closeDone
    System::Alloc 1024
    Pop $4
    StrCmp $4 0 closeHandle
    StrCpy $5 512
    System::Call 'kernel32::QueryFullProcessImageNameW(p r3, i 0, p r4, *i r5 r5) i.r6'
    StrCpy $7 ""
    ${If} $6 != 0
        System::Call 'kernel32::lstrcpynW(w .r7, p r4, i 512)'
    ${EndIf}
    System::Free $4
    StrCmp $7 "$INSTDIR\Lume.exe" 0 closeHandle
    IfSilent closeSend
    MessageBox MB_ICONINFORMATION|MB_OKCANCEL|MB_DEFBUTTON1 "检测到微光桌面正在运行。点击“确定”将自动退出微光并恢复系统桌面，然后继续操作。" /SD IDOK IDOK closeSend
    System::Call 'kernel32::CloseHandle(p r3)'
    SetErrorLevel 16
    Abort
closeSend:
    ; 发送 WM_APP+2 (0x8002, lume::quit)，由微光自行恢复任务栏与桌面图标并保存设置后退出。
    System::Call 'user32::PostMessageW(p r0, i 0x8002, p 0, p 0)'
    System::Call 'kernel32::WaitForSingleObject(p r3, i 8000) i.r6'
    System::Call 'kernel32::CloseHandle(p r3)'
    ${If} $6 != 0
        IfSilent closeDone
        MessageBox MB_ICONEXCLAMATION|MB_RETRYCANCEL "微光桌面尚未完全退出。请稍候点击“重试”，或手动退出微光后再重试。" /SD IDCANCEL IDRETRY closeLoop
        SetErrorLevel 13
        Abort
    ${EndIf}
    Goto closeDone
closeHandle:
    System::Call 'kernel32::CloseHandle(p r3)'
closeDone:
FunctionEnd
!macroend
!insertmacro DefineCloseRunning ""
!insertmacro DefineCloseRunning "un."

!macro CheckWritable PREFIX
    ; 先优雅退出同路径运行中的微光实例，再重试探测可写性以避开保护进程收尾与杀毒软件瞬时占用。
    ${If} ${FileExists} "$INSTDIR\Lume.exe"
    ${Do}
        Call ${PREFIX}CloseRunning
        StrCpy $R9 20
        IfSilent 0 +2
        StrCpy $R9 60
        ${Do}
            System::Call 'kernel32::CreateFileW(w "$INSTDIR\Lume.exe", i 0x40000000, i 7, p 0, i 3, i 0, p 0) p.r0'
            ${If} $0 != -1
                System::Call 'kernel32::CloseHandle(p r0)'
                Goto writableOk_${PREFIX}
            ${EndIf}
            IntOp $R9 $R9 - 1
            ${If} $R9 <= 0
                ${ExitDo}
            ${EndIf}
            Sleep 100
        ${Loop}
        IfSilent busy
        MessageBox MB_ICONEXCLAMATION|MB_RETRYCANCEL "微光程序文件当前仍被占用，暂时无法写入或移除。点击“重试”再次尝试，或点击“取消”中止。" /SD IDCANCEL IDRETRY +2
        Goto busy
    ${Loop}
writableOk_${PREFIX}:
    ${EndIf}
!macroend

Section "安装"
    ClearErrors
    EnumRegValue $0 HKCU "${KEY}" 0
    ${IfNot} ${Errors}
        ReadRegStr $0 HKCU "${KEY}" "Owner"
        ReadRegStr $1 HKCU "${KEY}" "InstallLocation"
        StrCmp $0 "${OWNER}" 0 foreign
        StrCmp $1 $INSTDIR 0 foreign
        ReadRegStr $OldVersion HKCU "${KEY}" "DisplayVersion"
        ReadRegDWORD $OldSize HKCU "${KEY}" "EstimatedSize"
        StrCmp $OldVersion "" foreign
        ${VersionCompare} "$OldVersion" "${VERSION}" $0
        ${If} $0 == 1
            !insertmacro Fail 12 "已安装更新版本的微光桌面。"
        ${EndIf}
        ReadRegStr $R1 HKCU "${KEY}" "File.Lume"
        ReadRegStr $R2 HKCU "${KEY}" "File.Uninstall"
        ReadRegStr $R3 HKCU "${KEY}" "File.License"
        ReadRegStr $R4 HKCU "${KEY}" "File.Notice"
        ReadRegStr $R5 HKCU "${KEY}" "File.Shortcut"
    ${EndIf}
    StrCpy $MadeLink 0
    StrCpy $MigratedLegacyLink 0
    StrCpy $WroteAppPath 0
    !insertmacro CheckFile "$INSTDIR\Lume.exe" "Lume"
    !insertmacro CheckFile "$INSTDIR\Uninstall.exe" "Uninstall"
    !insertmacro CheckFile "$INSTDIR\LICENSE" "License"
    !insertmacro CheckFile "$INSTDIR\NOTICE" "Notice"
    !insertmacro CheckFile "${LINK}" "Shortcut"
    ; 旧版本升级时，若存在由微光创建的纯中文快捷方式且尚未生成双语快捷方式，核对摘要后平滑迁移。
    ${If} $OldVersion != ""
    ${AndIfNot} ${FileExists} "${LINK}"
    ${AndIf} ${FileExists} "${LEGACY_LINK}"
        StrCpy $0 "${LEGACY_LINK}"
        Call Digest
        StrCmp $0 "" busy
        ${If} $0 == $R5
            StrCpy $MigratedLegacyLink 1
        ${EndIf}
    ${EndIf}
    !insertmacro CheckWritable ""

    ; 先完整写入同一卷的暂存目录，更新失败时可将原文件原位还原。
    ClearErrors
    StrCpy $MadeDir 0
    System::Call 'kernel32::GetFileAttributesW(w "$INSTDIR") i.r0'
    ${If} $0 == -1
        StrCpy $MadeDir 1
    ${Else}
        IntOp $1 $0 & 0x400
        ${If} $1 != 0
            Goto foreign
        ${EndIf}
    ${EndIf}
    CreateDirectory "$INSTDIR"
    IfErrors busy
    GetTempFileName $Stage "$INSTDIR"
    IfErrors busy
    Delete "$Stage"
    CreateDirectory "$Stage"
    IfErrors busy
    SetOutPath "$Stage"
    IfErrors cleanup
    File /oname=Lume.exe "${PAYLOAD}"
    File /oname=LICENSE "${LICENSE_FILE}"
    File /oname=NOTICE "${NOTICE_FILE}"
    WriteUninstaller "$Stage\Uninstall.exe"
    IfErrors cleanup
    FileOpen $0 "$Stage\Uninstall.exe" r
    IfErrors cleanup
    FileSeek $0 0 END $1
    FileClose $0
    IntOp $1 $1 + 1023
    IntOp $1 $1 / 1024
    IntOp $InstalledSize $1 + ${SIZE_KB}
    SetOutPath "$INSTDIR"
    IfErrors cleanup
    !insertmacro MoveFile "Lume.exe"
    !insertmacro MoveFile "LICENSE"
    !insertmacro MoveFile "NOTICE"
    !insertmacro MoveFile "Uninstall.exe"
    ${If} $MigratedLegacyLink == 1
        Rename "${LEGACY_LINK}" "$Stage\old-LegacyShortcut.lnk"
        IfErrors rollback
    ${EndIf}
    ${IfNot} ${FileExists} "${LINK}"
        CreateShortcut "${LINK}" "$INSTDIR\Lume.exe" "" "$INSTDIR\Lume.exe" 0 SW_SHOWNORMAL "" "Lume · ${TITLE}"
        IfErrors rollback
        StrCpy $MadeLink 1
    ${EndIf}

    ClearErrors
    WriteRegStr HKCU "${KEY}" "Owner" "${OWNER}"
    WriteRegStr HKCU "${KEY}" "DisplayName" "${DISPLAY_NAME}"
    WriteRegStr HKCU "${KEY}" "Publisher" "fangears"
    WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${KEY}" "DisplayIcon" '"$INSTDIR\Lume.exe",0'
    WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKCU "${KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${KEY}" "NoRepair" 1
    WriteRegDWORD HKCU "${KEY}" "EstimatedSize" $InstalledSize
    WriteRegStr HKCU "${KEY}" "DisplayVersion" "${VERSION}"
    IfErrors registerFailed
    ; 登记当前用户级 App Paths\Lume.exe，支持开始菜单与 Win+R 直接以 Lume 检索启动，不覆盖其他副本。
    ClearErrors
    ReadRegStr $0 HKCU "${APPPATHKEY}" ""
    ClearErrors
    ${If} $0 == ""
    ${OrIf} $0 == "$INSTDIR\Lume.exe"
        WriteRegStr HKCU "${APPPATHKEY}" "" "$INSTDIR\Lume.exe"
        WriteRegStr HKCU "${APPPATHKEY}" "Path" "$INSTDIR"
        IfErrors registerFailed
        ${If} $0 == ""
            StrCpy $WroteAppPath 1
        ${EndIf}
    ${EndIf}
    !insertmacro Remember "$INSTDIR\Lume.exe" "Lume"
    !insertmacro Remember "$INSTDIR\Uninstall.exe" "Uninstall"
    !insertmacro Remember "$INSTDIR\LICENSE" "License"
    !insertmacro Remember "$INSTDIR\NOTICE" "Notice"
    !insertmacro Remember "${LINK}" "Shortcut"

    Delete "$Stage\old-Lume.exe"
    Delete "$Stage\old-LICENSE"
    Delete "$Stage\old-NOTICE"
    Delete "$Stage\old-Uninstall.exe"
    Delete "$Stage\old-LegacyShortcut.lnk"
    RMDir "$Stage"
    SetErrorLevel 0
    Goto done

registerFailed:
    ${If} $WroteAppPath == 1
        DeleteRegKey HKCU "${APPPATHKEY}"
    ${EndIf}
    ${If} $OldVersion == ""
        DeleteRegKey HKCU "${KEY}"
    ${Else}
        WriteRegStr HKCU "${KEY}" "DisplayVersion" "$OldVersion"
        WriteRegDWORD HKCU "${KEY}" "EstimatedSize" $OldSize
        WriteRegStr HKCU "${KEY}" "File.Lume" "$R1"
        WriteRegStr HKCU "${KEY}" "File.Uninstall" "$R2"
        WriteRegStr HKCU "${KEY}" "File.License" "$R3"
        WriteRegStr HKCU "${KEY}" "File.Notice" "$R4"
        WriteRegStr HKCU "${KEY}" "File.Shortcut" "$R5"
    ${EndIf}
rollback:
    StrCmp $MadeLink 1 0 +2
    Delete "${LINK}"
    ${If} $MigratedLegacyLink == 1
    ${AndIf} ${FileExists} "$Stage\old-LegacyShortcut.lnk"
        Rename "$Stage\old-LegacyShortcut.lnk" "${LEGACY_LINK}"
    ${EndIf}
    !insertmacro UndoMove "Uninstall.exe"
    !insertmacro UndoMove "NOTICE"
    !insertmacro UndoMove "LICENSE"
    !insertmacro UndoMove "Lume.exe"
cleanup:
    SetOutPath "$TEMP"
    Delete "$Stage\Lume.exe"
    Delete "$Stage\LICENSE"
    Delete "$Stage\NOTICE"
    Delete "$Stage\Uninstall.exe"
    Delete "$Stage\old-Lume.exe"
    Delete "$Stage\old-LICENSE"
    Delete "$Stage\old-NOTICE"
    Delete "$Stage\old-Uninstall.exe"
    Delete "$Stage\old-LegacyShortcut.lnk"
    RMDir "$Stage"
    ${If} $MadeDir == 1
        RMDir "$INSTDIR"
    ${EndIf}
busy:
    !insertmacro Fail 13 "无法安装。请先退出微光，确认当前用户可以写入安装目录，再重新运行安装程序。"
foreign:
    !insertmacro Fail 14 "安装目录或开始菜单中有其他同名文件。为避免覆盖，安装已停止。"
done:
SectionEnd

!macro StageOwned NAME REGNAME
    ${If} ${FileExists} "$INSTDIR\${NAME}"
        StrCpy $0 "$INSTDIR\${NAME}"
        Call un.Digest
        StrCmp $0 "" unrollback
        ReadRegStr $1 HKCU "${KEY}" "File.${REGNAME}"
        ${If} $0 == $1
            ClearErrors
            Rename "$INSTDIR\${NAME}" "$Stage\${NAME}"
            IfErrors unrollback
        ${EndIf}
    ${EndIf}
!macroend

!macro RestoreOwned NAME
    ${If} ${FileExists} "$Stage\${NAME}"
        Rename "$Stage\${NAME}" "$INSTDIR\${NAME}"
    ${EndIf}
!macroend

; 仅卸载时处理。和应用一样核对原始字符串类型、字节数及完整命令，保留其他副本的同名值。
; 路径部分忽略大小写，命令参数（" --quiet"）严格区分大小写。
Function un.RemoveAutoStart
    StrCpy $0 '"$INSTDIR\Lume.exe" --quiet'
    StrLen $1 $0
    ${If} $1 > 260
        Return
    ${EndIf}
    IntOp $1 $1 + 1
    IntOp $2 $1 * 2
    ; 当前用户、64 位视图、仅查询与设置值。
    System::Call 'advapi32::RegOpenKeyExW(p 0x80000001, w "${RUNKEY}", i 0, i 0x103, *p .r3) i.r4'
    StrCmp $4 0 0 done
    System::Alloc $2
    Pop $5
    StrCmp $5 0 close
    System::Call 'advapi32::RegQueryValueExW(p r3, w "${RUNVALUE}", p 0, *i .r6, p r5, *i r2 r7) i.r4'
    StrCmp $4 0 0 release
    StrCmp $6 1 0 release
    StrCmp $7 $2 0 release
    System::Call 'kernel32::CompareStringOrdinal(w r0, i r1, p r5, i r1, i 1) i.r4'
    StrCmp $4 2 0 release
    System::Call 'kernel32::lstrcpynW(w .r8, p r5, i r1)'
    StrCpy $9 $8 "" -8
    StrCmpS $9 " --quiet" 0 release
    System::Call 'advapi32::RegDeleteValueW(p r3, w "${RUNVALUE}") i.r4'
release:
    System::Free $5
close:
    System::Call 'advapi32::RegCloseKey(p r3)'
done:
FunctionEnd

Function un.RemoveAppPath
    ReadRegStr $0 HKCU "${APPPATHKEY}" ""
    StrCmp $0 "$INSTDIR\Lume.exe" 0 done
    DeleteRegKey HKCU "${APPPATHKEY}"
done:
FunctionEnd

Section "Uninstall"
    SetOutPath "$TEMP"
    !insertmacro CheckWritable "un."
    ClearErrors
    GetTempFileName $Stage "$INSTDIR"
    IfErrors busy
    Delete "$Stage"
    CreateDirectory "$Stage"
    IfErrors busy
    !insertmacro StageOwned "Lume.exe" "Lume"
    !insertmacro StageOwned "LICENSE" "License"
    !insertmacro StageOwned "NOTICE" "Notice"
    !insertmacro StageOwned "Uninstall.exe" "Uninstall"
    ${If} ${FileExists} "${LINK}"
        StrCpy $0 "${LINK}"
        Call un.Digest
        StrCmp $0 "" unrollback
        ReadRegStr $1 HKCU "${KEY}" "File.Shortcut"
        ${If} $0 == $1
            ClearErrors
            Delete "${LINK}"
            IfErrors unrollback
        ${EndIf}
    ${ElseIf} ${FileExists} "${LEGACY_LINK}"
        StrCpy $0 "${LEGACY_LINK}"
        Call un.Digest
        StrCmp $0 "" unrollback
        ReadRegStr $1 HKCU "${KEY}" "File.Shortcut"
        ${If} $0 == $1
            ClearErrors
            Delete "${LEGACY_LINK}"
            IfErrors unrollback
        ${EndIf}
    ${EndIf}
    Call un.RemoveAutoStart
    Call un.RemoveAppPath
    DeleteRegKey HKCU "${KEY}"
    Delete "$Stage\Lume.exe"
    Delete "$Stage\LICENSE"
    Delete "$Stage\NOTICE"
    Delete "$Stage\Uninstall.exe"
    RMDir "$Stage"
    RMDir "$INSTDIR"
    SetErrorLevel 0
    Goto done
unrollback:
    !insertmacro RestoreOwned "Uninstall.exe"
    !insertmacro RestoreOwned "NOTICE"
    !insertmacro RestoreOwned "LICENSE"
    !insertmacro RestoreOwned "Lume.exe"
    RMDir "$Stage"
busy:
    !insertmacro Fail 13 "无法移除正在使用的文件，请先退出微光再卸载。"
done:
SectionEnd
