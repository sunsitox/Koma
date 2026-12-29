cmake_minimum_required(VERSION 3.21)

project(Koma VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network Test LinguistTools)
qt_standard_project_setup()

# ---------------------------------------------------------------- núcleo
set(DEPS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/.deps)
set(ORT_DIR ${DEPS_DIR}/onnxruntime)
if(NOT EXISTS ${ORT_DIR}/include/onnxruntime_c_api.h)
    message(FATAL_ERROR
        "Faltan las dependencias del OCR. Ejecuta primero:\n"
        "    py -3 tools/fetch_ocr_deps.py")
endif()

add_library(editortrad_core STATIC
    src/core/Types.cpp
    src/core/Types.h
    src/core/Document.cpp
    src/core/Document.h
    src/core/ImageLoader.cpp
    src/core/ImageLoader.h
    src/core/LineDetector.cpp
    src/core/LineDetector.h
    src/core/PluginInterfaces.h
    src/core/PluginManager.cpp
    src/core/PluginManager.h
    src/core/SecureStore.cpp
    src/core/SecureStore.h
)
target_include_directories(editortrad_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(editortrad_core PUBLIC Qt6::Core Qt6::Gui)
if(WIN32)
    # DPAPI: protección del sistema para las credenciales de traducción.
    target_link_libraries(editortrad_core PUBLIC crypt32)
endif()

# --------------------------------------------------------------- plugins
set(PLUGIN_OUTPUT_DIR ${CMAKE_BINARY_DIR}/plugins)

function(editortrad_add_plugin name)
    cmake_parse_arguments(P "" "" "SOURCES;LIBS" ${ARGN})
    add_library(${name} MODULE ${P_SOURCES})
    target_link_libraries(${name} PRIVATE editortrad_core ${P_LIBS})
    set_target_properties(${name} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY ${PLUGIN_OUTPUT_DIR}
        RUNTIME_OUTPUT_DIRECTORY ${PLUGIN_OUTPUT_DIR}
        PREFIX "")
endfunction()

editortrad_add_plugin(plugin_region_segmenter
    SOURCES
        plugins/region_segmenter/RegionSegmenterPlugin.h
        plugins/region_segmenter/RegionSegmenterPlugin.cpp
        plugins/region_segmenter/plugin.json
    LIBS Qt6::Gui
)

editortrad_add_plugin(plugin_txt_exporter
    SOURCES
        plugins/txt_exporter/TxtExporterPlugin.h
        plugins/txt_exporter/TxtExporterPlugin.cpp
        plugins/txt_exporter/plugin.json
    LIBS Qt6::Core
)

editortrad_add_plugin(plugin_libretranslate
    SOURCES
        plugins/libretranslate/LibreTranslatePlugin.h
        plugins/libretranslate/LibreTranslatePlugin.cpp
        plugins/libretranslate/plugin.json
    LIBS Qt6::Network
)

editortrad_add_plugin(plugin_google_translate
    SOURCES
        plugins/google_translate/GoogleTranslatePlugin.h
        plugins/google_translate/GoogleTranslatePlugin.cpp
        plugins/google_translate/plugin.json
    LIBS Qt6::Network
)

editortrad_add_plugin(plugin_deepl
    SOURCES
        plugins/deepl/DeepLPlugin.h
        plugins/deepl/DeepLPlugin.cpp
        plugins/deepl/plugin.json
    LIBS Qt6::Network
)

editortrad_add_plugin(plugin_edge_translate
    SOURCES
        plugins/edge_translate/EdgeTranslatePlugin.h
        plugins/edge_translate/EdgeTranslatePlugin.cpp
        plugins/edge_translate/plugin.json
    LIBS Qt6::Network
)

editortrad_add_plugin(plugin_onnx_ocr
    SOURCES
        plugins/onnx_ocr/OnnxOcrPlugin.h
        plugins/onnx_ocr/OnnxOcrPlugin.cpp
        plugins/onnx_ocr/RecEngine.h
        plugins/onnx_ocr/RecEngine.cpp
        plugins/onnx_ocr/DetEngine.h
        plugins/onnx_ocr/DetEngine.cpp
        plugins/onnx_ocr/LightFill.h
        plugins/onnx_ocr/OnnxRuntime.h
        plugins/onnx_ocr/OnnxRuntime.cpp
        plugins/onnx_ocr/OcrCacheKey.h
        plugins/onnx_ocr/OcrCacheKey.cpp
        plugins/onnx_ocr/OrtCompat.h
        plugins/onnx_ocr/plugin.json
    LIBS Qt6::Gui
)
target_include_directories(plugin_onnx_ocr PRIVATE ${ORT_DIR}/include)

editortrad_add_plugin(plugin_font_matcher
    SOURCES
        plugins/font_matcher/FontMatcherPlugin.h
        plugins/font_matcher/FontMatcherPlugin.cpp
        plugins/font_matcher/plugin.json
        assets/fonts/catalog.qrc
    LIBS Qt6::Gui
)

add_custom_target(editortrad_font_licenses ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts ${CMAKE_BINARY_DIR}/licenses/fonts
    COMMENT "Copiando catálogo tipográfico y licencias OFL")
add_dependencies(plugin_font_matcher editortrad_font_licenses)

# ------------------------------------------------------------ aplicación
qt_add_executable(editor-trad
    assets/app.qrc
    src/app/main.cpp
    src/app/MainWindow.cpp
    src/app/FontInstallWin.cpp
    src/app/FontInstallWin.h
    src/app/MainWindow.h
    src/app/ImageView.cpp
    src/app/ImageView.h
    src/app/SettingsDialog.cpp
    src/app/SettingsDialog.h
    src/app/OnlineFonts.cpp
    src/app/OnlineFonts.h
)
# En Windows es un programa de ventana: al abrirlo no sale una consola aparte.
# Los modos de consola (--ocr, --download-fonts, …) se enganchan a la consola
# del padre desde main.cpp cuando hace falta.
set_target_properties(editor-trad PROPERTIES OUTPUT_NAME "Koma" WIN32_EXECUTABLE TRUE)

if(WIN32)
    if(MINGW)
        # Keep Qt include paths out of windres: it splits paths with spaces.
        set(ET_ICON_OBJECT ${CMAKE_CURRENT_BINARY_DIR}/app-icon.obj)
        add_custom_command(OUTPUT ${ET_ICON_OBJECT}
            COMMAND ${CMAKE_RC_COMPILER} -O coff app.rc -o ${ET_ICON_OBJECT}
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/assets
            DEPENDS assets/app.rc assets/app-icon.ico
            VERBATIM)
        target_sources(editor-trad PRIVATE ${ET_ICON_OBJECT})
    else()
        target_sources(editor-trad PRIVATE assets/app.rc)
    endif()
endif()
target_link_libraries(editor-trad PRIVATE
    editortrad_core
    Qt6::Widgets
    Qt6::Network
    # QZipReader: descomprimir dentro de la app, sin lanzar PowerShell.
    Qt6::CorePrivate
)
add_dependencies(editor-trad
    plugin_region_segmenter
    plugin_txt_exporter
    plugin_libretranslate
    plugin_google_translate
    plugin_deepl
    plugin_edge_translate
    plugin_font_matcher
    plugin_onnx_ocr
)

find_program(ET_LRELEASE lrelease HINTS $ENV{QTDIR}/bin)
if(ET_LRELEASE)
    # Traducciones de Qt para los textos propios del framework: botones de los
    # diálogos (Abrir/Cancelar/Sí/No) y filtros de archivo. Se copian solo las
    # dos que usa la app, no el paquete entero de Qt.
    get_target_property(ET_QMAKE Qt6::qmake IMPORTED_LOCATION)
    execute_process(COMMAND "${ET_QMAKE}" -query QT_INSTALL_TRANSLATIONS
        OUTPUT_VARIABLE ET_QT_TRANSLATIONS OUTPUT_STRIP_TRAILING_WHITESPACE)
    add_custom_target(editortrad_translations ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/translations
        COMMAND ${ET_LRELEASE} ${CMAKE_CURRENT_SOURCE_DIR}/translations/editor-trad_en.ts
            -qm ${CMAKE_BINARY_DIR}/translations/editor-trad_en.qm
        COMMAND ${ET_LRELEASE} ${CMAKE_CURRENT_SOURCE_DIR}/translations/editor-trad_es.ts
            -qm ${CMAKE_BINARY_DIR}/translations/editor-trad_es.qm
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${ET_QT_TRANSLATIONS}/qtbase_en.qm
            ${CMAKE_BINARY_DIR}/translations/qtbase_en.qm
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${ET_QT_TRANSLATIONS}/qtbase_es.qm
            ${CMAKE_BINARY_DIR}/translations/qtbase_es.qm
        COMMENT "Compilando traducciones inglés/español")
    add_dependencies(editor-trad editortrad_translations)
    add_custom_command(TARGET editor-trad POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:editor-trad>/translations
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_BINARY_DIR}/translations/editor-trad_en.qm
            $<TARGET_FILE_DIR:editor-trad>/translations/editor-trad_en.qm
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_BINARY_DIR}/translations/editor-trad_es.qm
            $<TARGET_FILE_DIR:editor-trad>/translations/editor-trad_es.qm
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_BINARY_DIR}/translations/qtbase_en.qm
            $<TARGET_FILE_DIR:editor-trad>/translations/qtbase_en.qm
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_BINARY_DIR}/translations/qtbase_es.qm
            $<TARGET_FILE_DIR:editor-trad>/translations/qtbase_es.qm
        COMMENT "Copiando traducciones")
else()
    message(WARNING "No se encontró lrelease: la interfaz usará el idioma original.")
endif()

# Plugin de plataforma «offscreen», necesario para el modo --ocr sin pantalla.
execute_process(COMMAND "${ET_QMAKE}" -query QT_INSTALL_PLUGINS
    OUTPUT_VARIABLE ET_QT_PLUGINS OUTPUT_STRIP_TRAILING_WHITESPACE)

# Runtime de ONNX y modelos junto al ejecutable, para que funcione desde build/.
# Es un target ALL: los modelos y el runtime se sincronizan también cuando solo
# cambian los archivos de .deps y ningún ejecutable se vuelve a enlazar.
add_custom_target(editortrad_ocr_assets ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/models
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/platforms
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${ET_QT_PLUGINS}/platforms/qoffscreen.dll ${CMAKE_BINARY_DIR}/platforms/qoffscreen.dll
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${ORT_DIR}/bin/onnxruntime.dll ${CMAKE_BINARY_DIR}/onnxruntime.dll
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${DEPS_DIR}/models/det.onnx ${CMAKE_BINARY_DIR}/models/det.onnx
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${DEPS_DIR}/models/rec.onnx ${CMAKE_BINARY_DIR}/models/rec.onnx
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${DEPS_DIR}/models/ppocr_keys_v1.txt ${CMAKE_BINARY_DIR}/models/ppocr_keys_v1.txt
    COMMENT "Copiando runtime OCR y modelos")

# Modelos opcionales de PP-OCRv5: sin ellos se usa el chino de PP-OCRv4 y el
# idioma que dependa del modelo ausente no aparece en la lista del OCR.
foreach(ET_OPTIONAL_MODEL latin_rec en_rec cjk_rec korean_rec eslav_rec)
    if(EXISTS ${DEPS_DIR}/models/${ET_OPTIONAL_MODEL}.onnx)
        add_custom_target(editortrad_${ET_OPTIONAL_MODEL}_asset ALL
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${DEPS_DIR}/models/${ET_OPTIONAL_MODEL}.onnx
                ${CMAKE_BINARY_DIR}/models/${ET_OPTIONAL_MODEL}.onnx
            COMMENT "Copiando modelo ${ET_OPTIONAL_MODEL}")
        add_dependencies(editortrad_ocr_assets editortrad_${ET_OPTIONAL_MODEL}_asset)
    endif()
endforeach()

# Diccionarios que la exportación de PP-OCRv5 no lleva en los metadatos: se
# copian junto a sus modelos (CJK, coreano y eslavo).
foreach(ET_OPTIONAL_DICT ppocrv5_dict ppocrv5_korean_dict ppocrv5_eslav_dict)
    if(EXISTS ${DEPS_DIR}/models/${ET_OPTIONAL_DICT}.txt)
        add_custom_target(editortrad_${ET_OPTIONAL_DICT}_asset ALL
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${DEPS_DIR}/models/${ET_OPTIONAL_DICT}.txt
                ${CMAKE_BINARY_DIR}/models/${ET_OPTIONAL_DICT}.txt
            COMMENT "Copiando diccionario ${ET_OPTIONAL_DICT}")
        add_dependencies(editortrad_ocr_assets editortrad_${ET_OPTIONAL_DICT}_asset)
    endif()
endforeach()

# Léxicos de palabras frecuentes (japonés, coreano y chino) versionados en el
# proyecto: el OCR los usa para elegir entre lecturas alternativas del modelo.
foreach(ET_LEXICON lexicon_ja lexicon_ko lexicon_zh kanji_ja)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/plugins/onnx_ocr/data/${ET_LEXICON}.txt)
        add_custom_target(editortrad_${ET_LEXICON}_asset ALL
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${CMAKE_CURRENT_SOURCE_DIR}/plugins/onnx_ocr/data/${ET_LEXICON}.txt
                ${CMAKE_BINARY_DIR}/models/${ET_LEXICON}.txt
            COMMENT "Copiando léxico ${ET_LEXICON}")
        add_dependencies(editortrad_ocr_assets editortrad_${ET_LEXICON}_asset)
    endif()
endforeach()

# Despliegue de las DLL de Qt junto al ejecutable, para que funcione desde build/.
if(WIN32)
    get_filename_component(ET_QT_BIN "${ET_QT_PLUGINS}/../bin" ABSOLUTE)
    find_program(ET_WINDEPLOYQT windeployqt HINTS "${ET_QT_BIN}")
    if(ET_WINDEPLOYQT)
        # Koma usa Widgets: no necesita el compilador D3D del sistema. Aun así,
        # windeployqt sigue mencionando el dxcompiler opcional; es un aviso de
        # su comprobación, no del compilador, y no afecta al despliegue.
        add_custom_command(TARGET editor-trad POST_BUILD
            COMMAND "${ET_WINDEPLOYQT}" --release --no-translations --no-system-d3d-compiler
                "$<TARGET_FILE:editor-trad>"
            COMMENT "Desplegando DLL de Qt")
    else()
        message(WARNING "No se encontró windeployqt: copia las DLL de Qt a mano.")
    endif()
endif()

add_dependencies(editor-trad editortrad_ocr_assets)

# ---------------------------------------------------------------- pruebas
enable_testing()
if(WIN32)
    # WIC: decodificador del sistema para formatos que Qt no trae (WebP).
    target_link_libraries(editortrad_core PUBLIC ole32)
endif()

add_executable(test_core tests/test_core.cpp plugins/onnx_ocr/OcrCacheKey.cpp
    src/app/OnlineFonts.cpp src/app/OnlineFonts.h
    src/app/ImageView.cpp src/app/ImageView.h)
target_include_directories(test_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/plugins/onnx_ocr)
target_link_libraries(test_core PRIVATE editortrad_core Qt6::Test Qt6::Widgets Qt6::Network
    Qt6::CorePrivate)
target_compile_definitions(test_core PRIVATE ET_PLUGIN_DIR="${PLUGIN_OUTPUT_DIR}")
add_dependencies(test_core plugin_txt_exporter plugin_region_segmenter plugin_onnx_ocr
    plugin_libretranslate plugin_google_translate plugin_deepl plugin_edge_translate
    plugin_font_matcher editortrad_ocr_assets)
if(WIN32 AND ET_WINDEPLOYQT)
            add_custom_command(TARGET test_core POST_BUILD
            COMMAND "${ET_WINDEPLOYQT}" --release --no-translations --no-system-d3d-compiler
                "$<TARGET_FILE:test_core>"
            COMMENT "Desplegando DLL de Qt para las pruebas")
endif()
# El test pasa por un script que ejecuta la suite y publica su salida: así el
# ctest enseña cada caso y el total, y comprueba que el total dice 0 fallos.
add_executable(test_menubar tests/test_menubar.cpp
    src/app/MainWindow.cpp
    src/app/FontInstallWin.cpp
    src/app/ImageView.cpp
    src/app/SettingsDialog.cpp
    src/app/OnlineFonts.cpp
    assets/app.qrc
)
target_include_directories(test_menubar PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/plugins/onnx_ocr)
target_link_libraries(test_menubar PRIVATE editortrad_core Qt6::Test Qt6::Widgets Qt6::Network Qt6::CorePrivate)
target_compile_definitions(test_menubar PRIVATE ET_PLUGIN_DIR="${PLUGIN_OUTPUT_DIR}")
add_dependencies(test_menubar plugin_txt_exporter plugin_region_segmenter plugin_onnx_ocr
    plugin_libretranslate plugin_google_translate plugin_deepl plugin_edge_translate
    plugin_font_matcher editortrad_ocr_assets)
if(WIN32 AND ET_WINDEPLOYQT)
    add_custom_command(TARGET test_menubar POST_BUILD
        COMMAND "${ET_WINDEPLOYQT}" --release --no-translations --no-system-d3d-compiler
            "$<TARGET_FILE:test_menubar>"
        COMMENT "Desplegando DLL de Qt para test_menubar")
endif()
add_test(NAME menubar_click COMMAND $<TARGET_FILE:test_menubar>)

add_test(NAME core COMMAND ${CMAKE_COMMAND}
    -DTEST_EXE=$<TARGET_FILE:test_core>
    -DKOMA_EXE=$<TARGET_FILE:editor-trad>
    -DLANG_CORPUS=${CMAKE_CURRENT_SOURCE_DIR}/tests/ocr-corpus-lang
    -DLANG_HOLDOUT=${CMAKE_CURRENT_SOURCE_DIR}/tests/ocr-corpus-lang-holdout
    -DREPORT=${CMAKE_BINARY_DIR}/test_core_report.txt
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tests.cmake)
set_tests_properties(core PROPERTIES PASS_REGULAR_EXPRESSION "Totals: [0-9]+ passed, 0 failed")
