; Seewo Whiteboard Player · OBS Edition —— Windows 安装程序
;
; 安装位置：<OBS 安装目录>\plugins\<插件名>\<插件名>.dll  +  \data\
;   —— 对应 OBS 的便携插件路径 kPortablePluginPath = "../../plugins/%module%"
;   —— OBS 目录不固定在某一个盘：先读注册表，再扫所有盘符的常见落点，都不行就让用户自己选。
Unicode true

!define APPNAME     "Seewo Whiteboard Player"
!define APPSUB      "OBS Edition"
!define PLUGIN      "obs-hht-source"
!define VERSION     "1.2.0"
!define PUBLISHER   "沈诗淳 (xxjsynjd)"
!define HOMEPAGE    "https://github.com/xxjsynjd/Seewo-Whiteboard-Player-OBS-Edition"
!define UNKEY       "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PLUGIN}"

Name "${APPNAME} · ${APPSUB} ${VERSION}"
BrandingText "${APPNAME} · ${APPSUB} ${VERSION}"
OutFile "Seewo-Whiteboard-Player-1.2.0-setup.exe"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
SetCompressorDictSize 32

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"

!define MUI_ICON   "app.ico"
!define MUI_UNICON "app.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "welcome.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "welcome.bmp"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_BITMAP "header.bmp"
!define MUI_HEADERIMAGE_RIGHT
!define MUI_ABORTWARNING

!define MUI_WELCOMEPAGE_TITLE "安装 ${APPNAME}"
!define MUI_WELCOMEPAGE_TITLE_3LINES
!define MUI_WELCOMEPAGE_TEXT "把希沃白板课件直接搬进 OBS 播放。$\r$\n$\r$\n整页画面、页内音视频、页面转场、对象动画全部离线解码——不开希沃电脑端、不走官方投屏中转、不用浏览器源。$\r$\n$\r$\n插件会装进你 OBS 安装目录下的 plugins 文件夹，OBS 装在哪个盘都行。"
!define MUI_DIRECTORYPAGE_TEXT_TOP "确认插件安装位置。默认值是按你机器上的 OBS 安装目录算出来的；如果不对，点「浏览」改成你实际的 <OBS 目录>\plugins\obs-hht-source。"
!define MUI_LICENSEPAGE_TEXT_TOP "请阅读并同意许可协议"
!define MUI_FINISHPAGE_TITLE "${APPNAME} 安装完成"
!define MUI_FINISHPAGE_TEXT "重启 OBS Studio 后，在「来源」面板点 + ，即可看到「HHT 白板文档」。$\r$\n$\r$\n页内音视频需要系统里有 ffmpeg.exe / ffprobe.exe（放 OBS 安装目录或 PATH 即可）。"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "现在启动 OBS Studio"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchOBS
!define MUI_FINISHPAGE_LINK "项目主页 / 源码"
!define MUI_FINISHPAGE_LINK_LOCATION "${HOMEPAGE}"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "LICENSE"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_WELCOME
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH

!insertmacro MUI_LANGUAGE "SimpChinese"

Var OBSDir

Function LaunchOBS
  ${If} $OBSDir != ""
    Exec '"$OBSDir\bin\64bit\obs64.exe"'
  ${EndIf}
FunctionEnd

VIProductVersion "1.2.0.0"
VIAddVersionKey /LANG=2052 "ProductName"     "${APPNAME} · ${APPSUB}"
VIAddVersionKey /LANG=2052 "FileDescription" "OBS 希沃白板课件播放器安装程序"
VIAddVersionKey /LANG=2052 "FileVersion"     "${VERSION}"
VIAddVersionKey /LANG=2052 "ProductVersion"  "${VERSION}"
VIAddVersionKey /LANG=2052 "CompanyName"     "${PUBLISHER}"
VIAddVersionKey /LANG=2052 "LegalCopyright"  "MIT License"

; 每个盘符试几个常见落点（OBS 可能在 D:/E: 等任意盘，也可能是绿色解压版）
Function CheckDrive
  ${If} $OBSDir == ""
    StrCpy $2 "$9"
    ${If} ${FileExists} "$2obs-studio\bin\64bit\obs64.exe"
      StrCpy $OBSDir "$2obs-studio"
    ${ElseIf} ${FileExists} "$2Program Files\obs-studio\bin\64bit\obs64.exe"
      StrCpy $OBSDir "$2Program Files\obs-studio"
    ${ElseIf} ${FileExists} "$2Program Files (x86)\obs-studio\bin\64bit\obs64.exe"
      StrCpy $OBSDir "$2Program Files (x86)\obs-studio"
    ${ElseIf} ${FileExists} "$2OBS Studio\bin\64bit\obs64.exe"
      StrCpy $OBSDir "$2OBS Studio"
    ${EndIf}
  ${EndIf}
FunctionEnd

Function .onInit
  StrCpy $OBSDir ""

  ; 1) 注册表（部分安装包会写）
  ReadRegStr $0 HKLM "SOFTWARE\OBS Studio" "InstallDir"
  ${If} $0 != ""
  ${AndIf} ${FileExists} "$0\bin\64bit\obs64.exe"
    StrCpy $OBSDir "$0"
  ${EndIf}
  ReadRegStr $0 HKCU "SOFTWARE\OBS Studio" "InstallDir"
  ${If} $OBSDir == ""
  ${AndIf} $0 != ""
  ${AndIf} ${FileExists} "$0\bin\64bit\obs64.exe"
    StrCpy $OBSDir "$0"
  ${EndIf}

  ; 2) 扫所有盘符
  ${If} $OBSDir == ""
    ${GetDrives} "HDD|FDD" CheckDrive
  ${EndIf}

  ; 3) 兜底：给一个能改的默认值
  ${If} $OBSDir == ""
    StrCpy $OBSDir "$PROGRAMFILES64\obs-studio"
  ${EndIf}

  StrCpy $INSTDIR "$OBSDir\plugins\${PLUGIN}"
FunctionEnd

LangString DESC_MAIN ${LANG_SIMPCHINESE} "插件本体装到 <OBS 安装目录>\plugins\obs-hht-source\ ：dll 直接放这个文件夹，图标资源在 data\ 子目录。"
LangString DESC_ALT  ${LANG_SIMPCHINESE} "可选：再往 C:\ProgramData\obs-studio\plugins\obs-hht-source\ 放一份，给不读 OBS 目录 plugins 的旧版本用。不需要就别勾。"

Section "安装插件到 OBS 的 plugins 目录" SEC_MAIN
  SectionIn RO
  SetOutPath "$INSTDIR"
  File "obs-hht-source.dll"
  SetOutPath "$INSTDIR\data"
  File "res\icon.png"
  File "res\icon@256.png"
  SetOutPath "$INSTDIR"
  File "LICENSE"
  FileOpen $0 "$INSTDIR\安装说明.txt" w
  FileWrite $0 "Seewo Whiteboard Player · OBS Edition ${VERSION}$\r$\n"
  FileWrite $0 "==========================================$\r$\n$\r$\n"
  FileWrite $0 "安装位置：$INSTDIR$\r$\n"
  FileWrite $0 "  obs-hht-source.dll      插件本体$\r$\n"
  FileWrite $0 "  data\icon.png           图标资源$\r$\n$\r$\n"
  FileWrite $0 "这是 OBS 安装目录下的 plugins 子目录。$\r$\n"
  FileWrite $0 "换盘、换目录都能用，只要它在你 OBS 安装目录的 plugins 下面。$\r$\n$\r$\n"
  FileWrite $0 "用法：$\r$\n"
  FileWrite $0 "  1. 重启 OBS Studio$\r$\n"
  FileWrite $0 "  2. 来源面板点 +，选「HHT 白板文档」$\r$\n"
  FileWrite $0 "  3. 属性里选 .enbx / .deck / .hht 课件$\r$\n"
  FileWrite $0 "  4. 放映：选中源右键 →「交互」，在交互窗口里点右侧/滚轮/方向键翻页$\r$\n$\r$\n"
  FileWrite $0 "页内音视频需要 ffmpeg.exe 和 ffprobe.exe：$\r$\n"
  FileWrite $0 "  放到 OBS 安装目录（和 obs64.exe 同级）或任意 PATH 目录。$\r$\n$\r$\n"
  FileWrite $0 "卸载：控制面板 → 程序和功能 → ${APPNAME} · ${APPSUB}$\r$\n"
  FileClose $0

  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr HKLM "${UNKEY}" "DisplayName"     "${APPNAME} · ${APPSUB}"
  WriteRegStr HKLM "${UNKEY}" "DisplayVersion"  "${VERSION}"
  WriteRegStr HKLM "${UNKEY}" "Publisher"       "${PUBLISHER}"
  WriteRegStr HKLM "${UNKEY}" "URLInfoAbout"    "${HOMEPAGE}"
  WriteRegStr HKLM "${UNKEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKLM "${UNKEY}" "InstallLocation" "$INSTDIR"
  WriteRegDWORD HKLM "${UNKEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNKEY}" "NoRepair" 1
SectionEnd

Section /o "另外复制一份到 ProgramData（旧版兜底）" SEC_ALT
  SetShellVarContext all
  SetOutPath "$APPDATA\obs-studio\plugins\${PLUGIN}"
  File "obs-hht-source.dll"
  SetOutPath "$APPDATA\obs-studio\plugins\${PLUGIN}\data"
  File "res\icon.png"
  File "res\icon@256.png"
  SetShellVarContext current
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_MAIN} $(DESC_MAIN)
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_ALT}  $(DESC_ALT)
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; ── 卸载 ────────────────────────────────────────────────────
Section "Uninstall"
  Delete "$INSTDIR\obs-hht-source.dll"
  Delete "$INSTDIR\data\icon.png"
  Delete "$INSTDIR\data\icon@256.png"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\安装说明.txt"
  RMDir  "$INSTDIR\data"
  Delete "$INSTDIR\uninstall.exe"
  RMDir  "$INSTDIR"

  ; ProgramData 那份
  SetShellVarContext all
  Delete "$APPDATA\obs-studio\plugins\${PLUGIN}\obs-hht-source.dll"
  Delete "$APPDATA\obs-studio\plugins\${PLUGIN}\data\icon.png"
  Delete "$APPDATA\obs-studio\plugins\${PLUGIN}\data\icon@256.png"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\data"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}"

  ; 旧版安装器留下的布局
  SetShellVarContext current
  Delete "$APPDATA\obs-studio\plugins\${PLUGIN}\bin\64bit\obs-hht-source.dll"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\bin\64bit"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\bin"
  Delete "$APPDATA\obs-studio\plugins\${PLUGIN}\data\${PLUGIN}\icon.png"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\data\${PLUGIN}"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\data"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}"

  DeleteRegKey HKLM "${UNKEY}"
  DeleteRegKey HKCU "${UNKEY}"
SectionEnd
