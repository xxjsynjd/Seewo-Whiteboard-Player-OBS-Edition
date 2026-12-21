; Seewo Whiteboard Player · OBS Edition —— Windows 安装程序
;
; 安装位置按 OBS 33 的插件加载器（frontend/plugin-manager/PluginModuleLoader_Windows.cpp）来定：
;   新式全局路径：%ProgramData%\obs-studio\plugins\<Plugin>\<Plugin>.dll  +  <Plugin>\data\
;   （旧式 %APPDATA%\obs-studio\plugins 从 OBS 33 起不再自动扫描，用户目录要靠 OBS_PLUGINS_PATH 环境变量）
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
!define MUI_WELCOMEPAGE_TEXT "把希沃白板课件直接搬进 OBS 播放。$\r$\n$\r$\n整页画面、页内音视频、页面转场、对象动画全部离线解码——不开希沃电脑端、不走官方投屏中转、不用浏览器源。$\r$\n$\r$\n安装位置遵循 OBS 33 的插件加载规范：C:\ProgramData\obs-studio\plugins\obs-hht-source\ （旧版的 %APPDATA% 路径从 OBS 33 起不再自动扫描）"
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

Function .onInit
  ; 找 OBS：先看注册表，再看两个常见安装路径
  StrCpy $OBSDir ""
  ReadRegStr $0 HKLM "SOFTWARE\OBS Studio" "InstallDir"
  ${If} $0 != ""
  ${AndIf} ${FileExists} "$0\bin\64bit\obs64.exe"
    StrCpy $OBSDir "$0"
  ${EndIf}
  ${If} $OBSDir == ""
    ${If} ${FileExists} "$PROGRAMFILES64\obs-studio\bin\64bit\obs64.exe"
      StrCpy $OBSDir "$PROGRAMFILES64\obs-studio"
    ${ElseIf} ${FileExists} "$PROGRAMFILES\obs-studio\bin\64bit\obs64.exe"
      StrCpy $OBSDir "$PROGRAMFILES\obs-studio"
    ${EndIf}
  ${EndIf}
FunctionEnd

LangString DESC_GLOBAL ${LANG_SIMPCHINESE} "装到 C:\ProgramData\obs-studio\plugins\obs-hht-source\ ，这是 OBS 33 起 Windows 上第三方插件的全局目录，对所有用户生效，升级 OBS 也不会丢。"
LangString DESC_PORTABLE ${LANG_SIMPCHINESE} "仅当你用的是 OBS 便携版（目录里有 portable_mode.txt）时勾选：装到 OBS 目录旁边的 plugins\obs-hht-source\ ，随 OBS 一起带走。"

Section "安装插件（OBS 33 全局目录）" SEC_GLOBAL
  SectionIn RO
  ; NSIS 没有 $COMMONAPPDATA：切到 all-users 上下文后 $APPDATA 就是 C:\ProgramData
  SetShellVarContext all
  StrCpy $R0 "$APPDATA\obs-studio\plugins\${PLUGIN}"
  SetOutPath "$R0"
  File "obs-hht-source.dll"
  SetOutPath "$R0\data"
  File "res\icon.png"
  File "res\icon@256.png"
  SetOutPath "$R0"
  File "LICENSE"
  FileOpen $0 "$R0\安装说明.txt" w
  FileWrite $0 "Seewo Whiteboard Player · OBS Edition ${VERSION}$\r$\n"
  FileWrite $0 "==========================================$\r$\n$\r$\n"
  FileWrite $0 "安装位置：C:\ProgramData\obs-studio\plugins\${PLUGIN}\$\r$\n"
  FileWrite $0 "  obs-hht-source.dll      插件本体$\r$\n"
  FileWrite $0 "  data\icon.png           图标资源$\r$\n$\r$\n"
  FileWrite $0 "OBS 33 起，Windows 上第三方插件的全局目录是 C:\ProgramData\obs-studio\plugins\ ，$\r$\n"
  FileWrite $0 "每个插件一个子目录、dll 直接放子目录根部。旧版的 %APPDATA%\obs-studio\plugins\ $\r$\n"
  FileWrite $0 "从 OBS 33 起不再自动扫描（用户目录要靠 OBS_PLUGINS_PATH 环境变量）。$\r$\n$\r$\n"
  FileWrite $0 "用法：$\r$\n"
  FileWrite $0 "  1. 重启 OBS Studio$\r$\n"
  FileWrite $0 "  2. 来源面板点 +，选「HHT 白板文档」$\r$\n"
  FileWrite $0 "  3. 属性里选 .enbx / .deck / .hht 课件$\r$\n"
  FileWrite $0 "  4. 放映：选中源右键 →「交互」，在交互窗口里点右侧/滚轮/方向键翻页$\r$\n$\r$\n"
  FileWrite $0 "页内音视频需要 ffmpeg.exe 和 ffprobe.exe：$\r$\n"
  FileWrite $0 "  放到 OBS 安装目录（和 obs64.exe 同级）或任意 PATH 目录。$\r$\n$\r$\n"
  FileWrite $0 "卸载：控制面板 → 程序和功能 → ${APPNAME} · ${APPSUB}$\r$\n"
  FileClose $0

  WriteUninstaller "$R0\uninstall.exe"
  WriteRegStr HKLM "${UNKEY}" "DisplayName"     "${APPNAME} · ${APPSUB}"
  WriteRegStr HKLM "${UNKEY}" "DisplayVersion"  "${VERSION}"
  WriteRegStr HKLM "${UNKEY}" "Publisher"       "${PUBLISHER}"
  WriteRegStr HKLM "${UNKEY}" "URLInfoAbout"    "${HOMEPAGE}"
  WriteRegStr HKLM "${UNKEY}" "UninstallString" '"$R0\uninstall.exe"'
  WriteRegStr HKLM "${UNKEY}" "InstallLocation" "$R0"
  WriteRegDWORD HKLM "${UNKEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNKEY}" "NoRepair" 1
SectionEnd

Section /o "同时装到 OBS 便携版目录" SEC_PORTABLE
  ${If} $OBSDir == ""
    MessageBox MB_ICONSTOP "没找到 OBS 安装目录，无法判断便携版位置。$\r$\n请先安装 OBS Studio 后再勾选这一项。"
    Abort
  ${EndIf}
  SetOutPath "$OBSDir\..\plugins\${PLUGIN}"
  File "obs-hht-source.dll"
  SetOutPath "$OBSDir\..\plugins\${PLUGIN}\data"
  File "res\icon.png"
  File "res\icon@256.png"
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_GLOBAL}   $(DESC_GLOBAL)
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_PORTABLE} $(DESC_PORTABLE)
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; ── 卸载 ────────────────────────────────────────────────────
Section "Uninstall"
  SetShellVarContext all
  StrCpy $R0 "$APPDATA\obs-studio\plugins\${PLUGIN}"
  Delete "$R0\obs-hht-source.dll"
  Delete "$R0\data\icon.png"
  Delete "$R0\data\icon@256.png"
  Delete "$R0\LICENSE"
  Delete "$R0\安装说明.txt"
  RMDir  "$R0\data"
  Delete "$R0\uninstall.exe"
  RMDir  "$R0"

  ; 便携版那份
  ReadRegStr $0 HKLM "SOFTWARE\OBS Studio" "InstallDir"
  ${If} $0 != ""
    Delete "$0\..\plugins\${PLUGIN}\obs-hht-source.dll"
    Delete "$0\..\plugins\${PLUGIN}\data\icon.png"
    Delete "$0\..\plugins\${PLUGIN}\data\icon@256.png"
    RMDir  "$0\..\plugins\${PLUGIN}\data"
    RMDir  "$0\..\plugins\${PLUGIN}"
  ${EndIf}

  ; 旧版安装器留下的 %APPDATA% 布局（OBS 28–32 时代）
  SetShellVarContext current
  Delete "$APPDATA\obs-studio\plugins\${PLUGIN}\bin\64bit\obs-hht-source.dll"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\bin\64bit"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\bin"
  Delete "$APPDATA\obs-studio\plugins\${PLUGIN}\data\${PLUGIN}\icon.png"
  Delete "$APPDATA\obs-studio\plugins\${PLUGIN}\data\${PLUGIN}\icon@256.png"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\data\${PLUGIN}"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}\data"
  RMDir  "$APPDATA\obs-studio\plugins\${PLUGIN}"

  DeleteRegKey HKLM "${UNKEY}"
  DeleteRegKey HKCU "${UNKEY}"
SectionEnd
