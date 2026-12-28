; Instalador de Windows de 64 bits. Lo compila scripts/build-windows.sh, que define
; VERSION, STAGE (lo que se reparte), LISTA y LISTA_VST (ordenes de borrado) y SALIDA.
Unicode true
!include MUI2.nsh
!include x64.nsh
!include WinVer.nsh

Name "pipoTempoIA"
OutFile "${SALIDA}"
InstallDir "$PROGRAMFILES64\pipoTempoIA"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
ManifestDPIAware true
!define UN "Software\Microsoft\Windows\CurrentVersion\Uninstall\pipoTempoIA"

!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_FUNCTION Abrir
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Spanish"

VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=${LANG_SPANISH} ProductName "pipoTempoIA"
VIAddVersionKey /LANG=${LANG_SPANISH} CompanyName "Blakor"
VIAddVersionKey /LANG=${LANG_SPANISH} FileDescription "Instalador de pipoTempoIA"
VIAddVersionKey /LANG=${LANG_SPANISH} FileVersion "${VERSION}"
VIAddVersionKey /LANG=${LANG_SPANISH} ProductVersion "${VERSION}"
VIAddVersionKey /LANG=${LANG_SPANISH} LegalCopyright "© 2026 Blakor"

; El programa instalado no debe abrirse como administrador: se lanza a traves del explorador.
Function Abrir
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\pipoTempoIA.exe"'
FunctionEnd

!macro Comun
  SetShellVarContext all
  SetRegView 64
!macroend

Function .onInit
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP "pipoTempoIA necesita Windows 10 u 11 de 64 bits." /SD IDOK
    Abort
  ${EndIf}
  !insertmacro Comun
FunctionEnd

Function un.onInit
  !insertmacro Comun
FunctionEnd

; Con la app o un DAW abiertos no se podrian sustituir ni borrar sus archivos.
!macro Libre un
  Function ${un}Libre
    Exch $1
    reintentar:
    ${If} ${FileExists} "$1"
      ClearErrors
      FileOpen $0 "$1" a
      ${If} ${Errors}
        MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "pipoTempoIA está en uso. Cierra el programa y tu DAW y pulsa Reintentar." /SD IDCANCEL IDRETRY reintentar
        Abort
      ${EndIf}
      FileClose $0
    ${EndIf}
    Pop $1
  FunctionEnd
!macroend
!insertmacro Libre ""
!insertmacro Libre "un."
!macro Comprobar un ruta
  Push "${ruta}"
  Call ${un}Libre
!macroend

Section "Programa" SecApp
  SectionIn RO
  !insertmacro Comprobar "" "$INSTDIR\pipoTempoIA.exe"
  SetOutPath "$INSTDIR"
  File "${STAGE}\Standalone\*.*"
  File "${STAGE}\LEEME.txt"
  SetOutPath "$INSTDIR\Licencias"
  File "${STAGE}\Licencias\*.*"
  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\Desinstalar.exe"
  CreateShortcut "$SMPROGRAMS\pipoTempoIA.lnk" "$INSTDIR\pipoTempoIA.exe"
  WriteRegStr HKLM "${UN}" "DisplayName" "pipoTempoIA"
  WriteRegStr HKLM "${UN}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UN}" "Publisher" "Blakor"
  WriteRegStr HKLM "${UN}" "DisplayIcon" "$INSTDIR\pipoTempoIA.exe"
  WriteRegStr HKLM "${UN}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UN}" "UninstallString" '"$INSTDIR\Desinstalar.exe"'
  WriteRegDWORD HKLM "${UN}" "NoModify" 1
  WriteRegDWORD HKLM "${UN}" "NoRepair" 1
SectionEnd

Section "Plugin VST3 para tu DAW" SecVst
  !insertmacro Comprobar "" "$COMMONFILES64\VST3\pipoTempoIA.vst3\Contents\x86_64-win\pipoTempoIA.vst3"
  SetOutPath "$COMMONFILES64\VST3\pipoTempoIA.vst3"
  File /r "${STAGE}\VST3\pipoTempoIA.vst3\*.*"
  SetOutPath "$INSTDIR"
  WriteRegDWORD HKLM "${UN}" "Vst3" 1
SectionEnd

; onnxruntime.dll usa el redistribuible de Visual C++; no se puede incluir desde aqui.
Section "-Comprobaciones"
  ${DisableX64FSRedirection}
  ${IfNot} ${FileExists} "$SYSDIR\msvcp140.dll"
  ${OrIfNot} ${FileExists} "$SYSDIR\vcruntime140_1.dll"
  ${OrIfNot} ${FileExists} "$SYSDIR\msvcp140_1.dll"
    MessageBox MB_ICONINFORMATION "Para la detección con IA falta «Microsoft Visual C++ Redistributable 2015-2022 (x64)». Descárgalo de Microsoft:$\r$\n$\r$\nhttps://aka.ms/vs/17/release/vc_redist.x64.exe" /SD IDOK
  ${EndIf}
  ${EnableX64FSRedirection}
SectionEnd

; Solo se borra lo que puso el instalador. Los datos de cada persona (AppData) se conservan.
Section "Uninstall"
  !insertmacro Comprobar "un." "$INSTDIR\pipoTempoIA.exe"
  ReadRegDWORD $2 HKLM "${UN}" "Vst3"
  ${If} $2 = 1
    !insertmacro Comprobar "un." "$COMMONFILES64\VST3\pipoTempoIA.vst3\Contents\x86_64-win\pipoTempoIA.vst3"
    !include "${LISTA_VST}"
  ${EndIf}
  Delete "$INSTDIR\LEEME.txt"
  Delete "$INSTDIR\Desinstalar.exe"
  !include "${LISTA}"
  Delete "$SMPROGRAMS\pipoTempoIA.lnk"
  DeleteRegKey HKLM "${UN}"
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecApp} "La aplicación independiente, con acceso directo en el menú Inicio."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecVst} "Para FL Studio, Ableton, Cubase, Reaper y otros."
!insertmacro MUI_FUNCTION_DESCRIPTION_END
