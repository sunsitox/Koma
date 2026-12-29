; Instalador de Koma para Windows (Inno Setup 6).
;
; No lo compiles a mano: usa  py -3 tools/make_installer.py
; Ese script crea antes el paquete de dist/ y pasa la versión y la carpeta del
; paquete a este archivo.
;
; La instalación tiene dos partes:
;   - Base: se instala siempre y no se puede desmarcar (ejecutable, Qt, OCR,
;     modelos de lectura y exportación de texto).
;   - Componentes opcionales: el usuario elige en la página «Selección de
;     componentes» qué plugins y qué modelos de idioma quiere.

#ifndef MyAppVersion
  #define MyAppVersion "0.2.1"
#endif
#ifndef PayloadDir
  #define PayloadDir "..\dist\Koma-" + MyAppVersion + "-win64"
#endif

#define MyAppName "Koma"
#define MyAppExeName "Koma.exe"

[Setup]
AppId={{8B3F5C1E-9D2A-4E77-A1C6-5B9F7E2D4C18}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppName}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
; Instalación por usuario: no pide administrador y no toca otros perfiles.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
; Permite elegir la carpeta de instalación.
DisableDirPage=no
OutputDir=..\dist
OutputBaseFilename=Koma-{#MyAppVersion}-win64-setup
SetupIconFile=..\assets\app-icon.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
WizardStyle=modern
; Ventana redimensionable: el tamaño se fija en [Code] (1280x820).
WizardResizable=yes
Compression=lzma2/max
SolidCompression=yes
CloseApplications=yes
UsePreviousAppDir=yes
; Muestra el diálogo para elegir idioma (inglés o español).
ShowLanguageDialog=yes
UsePreviousLanguage=yes
VersionInfoVersion={#MyAppVersion}.0
VersionInfoDescription={#MyAppName} setup

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"

[Messages]
; La descripción estándar de esta página es más larga que la ventana y se
; cortaba a la derecha. Esta versión cabe entera.
english.SelectComponentsDesc=Select the components you want to install.
english.SelectComponentsLabel2=Tick or clear components. Click Next when ready.
spanish.SelectComponentsDesc=Marque los componentes que desee instalar.
spanish.SelectComponentsLabel2=Marque o desmarque componentes. Haga clic en Siguiente.

[CustomMessages]
english.typeFull=Full installation (every plugin and OCR model)
english.typeCustom=Custom installation
english.compBase=Base (required): OCR with its base models and text export
english.compFonts=Font recognition (font matcher plugin, about 9 MB)
english.compEdge=Translation with Edge Translate (no key needed)
english.compGoogle=Translation with Google Translate (no key needed)
english.compDeepl=Translation with DeepL (needs your own key)
english.compLibre=Translation with LibreTranslate (needs your own server)
english.compKorean=OCR model for Korean (about 14 MB)
english.compRussian=OCR model for Russian and Cyrillic (about 8 MB)
spanish.typeFull=Instalación completa (todos los plugins y modelos de OCR)
spanish.typeCustom=Instalación personalizada
spanish.compBase=Base (obligatoria): OCR con sus modelos base y exportación de texto
spanish.compFonts=Reconocimiento de tipografías (plugin, unos 9 MB)
spanish.compEdge=Traducción con Edge Translate (no pide clave)
spanish.compGoogle=Traducción con Google Translate (no pide clave)
spanish.compDeepl=Traducción con DeepL (pide tu propia clave)
spanish.compLibre=Traducción con LibreTranslate (pide tu propio servidor)
spanish.compKorean=Modelo de OCR para coreano (unos 14 MB)
spanish.compRussian=Modelo de OCR para ruso y cirílico (unos 8 MB)

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Types]
; La instalación completa viene marcada: el usuario desmarca lo que no quiera.
Name: "full"; Description: "{cm:typeFull}"
Name: "custom"; Description: "{cm:typeCustom}"; Flags: iscustom

[Components]
; La base no se puede desmarcar: sin ella la aplicación no arranca.
Name: "base"; Description: "{cm:compBase}"; Types: full; Flags: fixed
Name: "fonts"; Description: "{cm:compFonts}"; Types: full
Name: "plugin_edge"; Description: "{cm:compEdge}"; Types: full
Name: "plugin_google"; Description: "{cm:compGoogle}"; Types: full
; DeepL y LibreTranslate piden clave o servidor propio: solo en completas.
Name: "plugin_deepl"; Description: "{cm:compDeepl}"; Types: full
Name: "plugin_libre"; Description: "{cm:compLibre}"; Types: full
; Los modelos de coreano y ruso pesan: solo en completas.
Name: "ocr_korean"; Description: "{cm:compKorean}"; Types: full
Name: "ocr_russian"; Description: "{cm:compRussian}"; Types: full

[InstallDelete]
; Al actualizar, un componente que se desmarca tiene que desaparecer de verdad.
; El paquete se copia después, así que los componentes marcados vuelven.
Type: files; Name: "{app}\plugins\plugin_font_matcher.dll"
Type: files; Name: "{app}\plugins\plugin_edge_translate.dll"
Type: files; Name: "{app}\plugins\plugin_google_translate.dll"
Type: files; Name: "{app}\plugins\plugin_deepl.dll"
Type: files; Name: "{app}\plugins\plugin_libretranslate.dll"
Type: files; Name: "{app}\models\korean_rec.onnx"
Type: files; Name: "{app}\models\ppocrv5_korean_dict.txt"
Type: files; Name: "{app}\models\eslav_rec.onnx"
Type: files; Name: "{app}\models\ppocrv5_eslav_dict.txt"
; Modelo chino de reserva de una versión anterior: ya no se usa.
Type: files; Name: "{app}\models\rec.onnx"

[Files]
; ---------------------------------------------------------------- Base
Source: "{#PayloadDir}\Koma.exe"; DestDir: "{app}"; Flags: ignoreversion
; Qt, ONNX Runtime y las DLL del compilador.
Source: "{#PayloadDir}\*.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PayloadDir}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PayloadDir}\platforms\*"; DestDir: "{app}\platforms"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\imageformats\*"; DestDir: "{app}\imageformats"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\styles\*"; DestDir: "{app}\styles"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\tls\*"; DestDir: "{app}\tls"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\networkinformation\*"; DestDir: "{app}\networkinformation"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\iconengines\*"; DestDir: "{app}\iconengines"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\generic\*"; DestDir: "{app}\generic"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\translations\*"; DestDir: "{app}\translations"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#PayloadDir}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs createallsubdirs

; OCR y segmentación de regiones: parte fija.
Source: "{#PayloadDir}\plugins\plugin_onnx_ocr.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion
Source: "{#PayloadDir}\plugins\plugin_region_segmenter.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion
; Exportación de texto: parte fija, la app la ofrece en Archivo → Exportar.
Source: "{#PayloadDir}\plugins\plugin_txt_exporter.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion

; Modelos de lectura: detección, chino/japonés (modelo principal), latino e
; inglés. Siempre van.
Source: "{#PayloadDir}\models\det.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#PayloadDir}\models\cjk_rec.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#PayloadDir}\models\ppocrv5_dict.txt"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#PayloadDir}\models\latin_rec.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#PayloadDir}\models\en_rec.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "{#PayloadDir}\models\ppocr_keys_v1.txt"; DestDir: "{app}\models"; Flags: ignoreversion

; ------------------------------------------------- Componentes opcionales
Source: "{#PayloadDir}\plugins\plugin_font_matcher.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion; Components: fonts
Source: "{#PayloadDir}\plugins\plugin_edge_translate.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion; Components: plugin_edge
Source: "{#PayloadDir}\plugins\plugin_google_translate.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion; Components: plugin_google
Source: "{#PayloadDir}\plugins\plugin_deepl.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion; Components: plugin_deepl
Source: "{#PayloadDir}\plugins\plugin_libretranslate.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion; Components: plugin_libre
Source: "{#PayloadDir}\models\korean_rec.onnx"; DestDir: "{app}\models"; Flags: ignoreversion; Components: ocr_korean
Source: "{#PayloadDir}\models\ppocrv5_korean_dict.txt"; DestDir: "{app}\models"; Flags: ignoreversion; Components: ocr_korean
Source: "{#PayloadDir}\models\eslav_rec.onnx"; DestDir: "{app}\models"; Flags: ignoreversion; Components: ocr_russian
Source: "{#PayloadDir}\models\ppocrv5_eslav_dict.txt"; DestDir: "{app}\models"; Flags: ignoreversion; Components: ocr_russian

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[Code]
// La ventana se abre ya a 1280x820. Con WizardResizable=yes, Inno recoloca la
// lista de componentes, la línea de espacio en disco y los botones.
procedure InitializeWizard;
begin
  WizardForm.Width := 1280;
  WizardForm.Height := 820;
end;
