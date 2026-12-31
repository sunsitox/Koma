#include "MainWindow.h"

#include "core/Document.h"
#include "core/ImageLoader.h"
#include "core/PluginManager.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QSettings>
#include <QTranslator>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHash>
#include <QImage>
#include <QIcon>
#include <QListWidget>

#include "OnlineFonts.h"
#include "SettingsDialog.h"
#include <QElapsedTimer>
#include <QRect>
#include <QTabWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QStringList>
#include <QTextStream>
#include <QMessageBox>
#include <QDialogButtonBox>
#include <QComboBox>
#include <QCheckBox>
#include <QDirIterator>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QTextEdit>
#include <QAction>
#include <QFrame>
#include <QMenu>
#include <QMenuBar>
#include <QToolBar>
#include <QToolButton>
#include <algorithm>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

/// Lee una geometría «1340x700» de la línea de comandos.
bool parseSize(const QString &text, QSize *size)
{
    static const QRegularExpression pattern(QStringLiteral("^(\\d{3,4})x(\\d{3,4})$"));
    const QRegularExpressionMatch match = pattern.match(text);
    if (!match.hasMatch())
        return false;
    *size = QSize(match.captured(1).toInt(), match.captured(2).toInt());
    return true;
}

/// Comprueba que la app carga sus traducciones y las de Qt para un idioma.
/// Se ejecuta con --translation-check es|en, sin tocar los ajustes guardados.
int runTranslationCheck(const QString &code)
{
    QTextStream out(stdout);
    const QString dir = QCoreApplication::applicationDirPath() + QStringLiteral("/translations");
    QTranslator appTranslator;
    QTranslator qtTranslator;
    const QString appPath = dir + QStringLiteral("/editor-trad_") + code + QStringLiteral(".qm");
    const QString qtPath = dir + QStringLiteral("/qtbase_") + code + QStringLiteral(".qm");
    const bool qtOk = qtTranslator.load(qtPath);
    const bool appOk = appTranslator.load(appPath);
    // Qt consulta primero la última traducción instalada: la app va al final
    // para que sus textos ganen a los de Qt.
    if (qtOk)
        QCoreApplication::installTranslator(&qtTranslator);
    if (appOk)
        QCoreApplication::installTranslator(&appTranslator);

    out << "IDIOMA: " << code << Qt::endl;
    out << "PROPIA: " << appPath << " cargada=" << appOk << Qt::endl;
    out << "QT: " << qtPath << " cargada=" << qtOk << Qt::endl;
    out << "TEXTO Abrir imagen: "
        << QCoreApplication::translate("MainWindow", "Abrir imagen…") << Qt::endl;
    out << "TEXTO Ajustes: "
        << QCoreApplication::translate("MainWindow", "Ajustes…") << Qt::endl;
    out << "TEXTO Editar: "
        << QCoreApplication::translate("MainWindow", "Editar") << Qt::endl;
    out << "FILTRO: "
        << QCoreApplication::translate("MainWindow", "Imágenes (*.png *.jpg *.jpeg *.webp *.bmp *.gif)")
        << Qt::endl;
    QDialogButtonBox box(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    out << "BOTONES: " << box.button(QDialogButtonBox::Ok)->text() << " / "
        << box.button(QDialogButtonBox::Cancel)->text() << Qt::endl;
    return (appOk && qtOk) ? 0 : 1;
}

/// Comprueba que las acciones de bloque están todas en el desplegable y en el
/// menú contextual, y que la tarjeta no tiene botones sueltos. Lo usa
/// --ui-actions-check.
int runUiActionsCheck()
{
    QTextStream out(stdout);
    MainWindow window;
    window.resize(1040, 620);
    window.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    auto *list = window.findChild<QListWidget *>(QStringLiteral("blockList"));
    auto *edit = window.findChild<QToolButton *>(QStringLiteral("editMenuButton"));
    auto *card = window.findChild<QFrame *>(QStringLiteral("blocksCard"));
    auto *bar = window.findChild<QToolBar *>(QStringLiteral("mainToolBar"));
    if (!list || !edit || !edit->menu() || !card || !bar) {
        out << "FALLO: falta la lista, el desplegable Editar, la tarjeta o la barra" << Qt::endl;
        return 1;
    }

    QStringList editTitles;
    for (QAction *action : edit->menu()->actions()) {
        if (!action->isSeparator())
            editTitles << action->text();
    }
    out << "MENU_EDITAR: " << editTitles.join(QStringLiteral(" | ")) << Qt::endl;

    QStringList barTitles;
    for (QAction *action : bar->actions()) {
        if (!action->isSeparator() && !action->text().isEmpty())
            barTitles << action->text();
    }
    out << "BARRA: " << barTitles.join(QStringLiteral(" | ")) << Qt::endl;

    const int cardButtons = card->findChildren<QPushButton *>().size();
    out << "BOTONES_TARJETA: " << cardButtons << Qt::endl;
    const bool contextMenu = list->contextMenuPolicy() == Qt::CustomContextMenu;
    out << "MENU_CONTEXTUAL: " << (contextMenu ? 1 : 0) << Qt::endl;

    // Las acciones de bloque tienen que estar en el desplegable y
    // habilitadas; el atajo sigue registrado en la ventana.
    int enabled = 0;
    for (QAction *action : edit->menu()->actions()) {
        if (!action->isSeparator() && action->isEnabled())
            ++enabled;
    }
    out << "ACCIONES_ACTIVAS: " << enabled << Qt::endl;
    out << "TAMANO_MINIMO: " << window.minimumWidth() << "x" << window.minimumHeight()
        << Qt::endl;

    // Barra: Abrir imagen, Abrir proyecto (ambos como icono), Detectar,
    // Traducir todo, Traducir bloque. El botón de icono «Leer región» y el
    // desplegable «Editar» (widget) no aportan texto.
    const bool ok = editTitles.size() == 10 && enabled == 10 && cardButtons == 0
        && contextMenu && barTitles.size() == 5;
    out << "TAMANO_MINIMO_EXIGIDO: 1040x620" << Qt::endl;
    out << "RESULTADO: " << (ok ? "OK" : "FALLO") << Qt::endl;
    return ok ? 0 : 1;
}

int checkPlugins()
{
    QTextStream out(stdout);
    et::PluginManager manager;
    manager.loadFromDirectory(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));

    out << "Carpeta: " << manager.pluginDirectory() << Qt::endl;
    out << "OCR: " << manager.ocrProviders().size() << Qt::endl;
    out << "Traducción: " << manager.translationProviders().size() << Qt::endl;
    out << "Tipografías: " << manager.fontMatchers().size() << Qt::endl;
    out << "Exportadores: " << manager.exporters().size() << Qt::endl;
    for (et::IOcrProvider *provider : manager.ocrProviders()) {
        out << "  OCR disponible: " << provider->displayName() << " (" << provider->id() << ")"
            << Qt::endl;
        // Idiomas de lectura: el plugin oculta los que no tienen modelo, así
        // que aquí se ve qué modelos se instalaron.
        out << "    Idiomas: " << provider->languages().join(QStringLiteral(", ")) << Qt::endl;
    }

    for (const QString &diagnostic : manager.diagnostics())
        out << "Aviso: " << diagnostic << Qt::endl;

    // La base es el OCR; el resto de plugins son opcionales y se eligen en el
    // instalador. Sin traducción o sin comparador la app abre igual, así que
    // su ausencia no es un fallo de la instalación.
    const bool baseReady = !manager.ocrProviders().isEmpty();
    QStringList missingOptional;
    if (manager.translationProviders().isEmpty())
        missingOptional << QStringLiteral("traducción");
    if (manager.fontMatchers().isEmpty())
        missingOptional << QStringLiteral("tipografías");
    if (manager.exporters().isEmpty())
        missingOptional << QStringLiteral("exportación de texto");

    if (baseReady) {
        out << "OK: base lista" << Qt::endl;
        if (!missingOptional.isEmpty())
            out << "Opcionales no instalados: " << missingOptional.join(QStringLiteral(", "))
                << Qt::endl;
    } else {
        out << "FALTA la base: no hay proveedor de OCR" << Qt::endl;
    }
    return baseReady ? 0 : 1;
}

/// Ejecuta el OCR real sobre una imagen y muestra el texto por región.
/// Devuelve 0 solo si al menos una región trajo texto reconocido.
int runOcr(const QString &path, const QString &language, int alternatives = 1)
{
    QTextStream out(stdout);

    et::PluginManager manager;
    manager.loadFromDirectory(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));

    et::IOcrProvider *provider = manager.ocrProvider(QStringLiteral("onnx-ocr"));
    if (!provider) {
        out << "Error: no se cargó el plugin de OCR." << Qt::endl;
        for (const QString &diagnostic : manager.diagnostics())
            out << "  " << diagnostic << Qt::endl;
        return 2;
    }

    const QImage image = et::loadImageFile(path);
    if (image.isNull()) {
        out << "Error: no se pudo abrir la imagen " << path << Qt::endl;
        return 2;
    }

    et::OcrRequest request;
    request.image = image;
    request.language = language;
    request.alternatives = qBound(1, alternatives, 3);
    const et::OcrResponse response = provider->detect(request);

    if (!response.ok) {
        out << "Error del OCR: " << response.error << Qt::endl;
        return 1;
    }

    out << "IMAGEN: " << QFileInfo(path).fileName() << " (" << image.width() << " x "
        << image.height() << ")" << Qt::endl;
    out << "MOTOR: " << response.engine << Qt::endl;

    int index = 1;
    int withText = 0;
    for (const et::DetectedRegion &region : response.regions) {
        const QRectF rect = region.rect;
        out << index++ << ". [x=" << qRound(rect.x()) << " y=" << qRound(rect.y())
            << " " << qRound(rect.width()) << "x" << qRound(rect.height()) << "] "
            << (region.vertical ? "V " : "H ");
        if (region.text.isEmpty()) {
            out << "(sin texto)";
        } else {
            out << region.text;
            if (region.confidence >= 0.0)
                out << "   [confianza " << qRound(region.confidence * 100) << "%]";
            ++withText;
        }
        out << Qt::endl;
        for (const QString &alternative : region.alternatives)
            out << "     alternativa: " << alternative << Qt::endl;
    }

    out << "TOTAL: " << response.regions.size() << " regiones, " << withText
        << " con texto reconocido" << Qt::endl;
    for (const QString &warning : response.warnings)
        out << "Aviso: " << warning << Qt::endl;

    return withText > 0 ? 0 : 1;
}

/// Escanea un imagen por la ruta real de la ventana y deja por escrito lo que
/// el visor tiene que dibujar: bloque, rectángulo, polígono y texto. Después
/// ejecuta «Separar bloque en líneas» sobre un bloque y vuelve a escribir el
/// resultado, para comprobar que la acción no es un no-op.
int runUiBlocks(const QString &imagePath, const QString &outPath, const QString &shotPath,
                int splitIndex)
{
    QTextStream out(stdout);
    MainWindow window;
    window.resize(1280, 820);
    window.openPath(imagePath);
    window.show();
    if (!window.scanNow()) {
        out << "FALLO: el escaneo no terminó" << Qt::endl;
        return 1;
    }

    auto writeBlocks = [&out](const QString &path, const QStringList &lines) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
            return false;
        QTextStream stream(&file);
        stream.setEncoding(QStringConverter::Utf8);
        for (const QString &line : lines)
            stream << line << Qt::endl;
        return true;
    };

    const QStringList scanned = window.blockDump();
    if (!writeBlocks(outPath, scanned)) {
        out << "FALLO: no se pudo escribir " << outPath << Qt::endl;
        return 1;
    }
    if (!shotPath.isEmpty())
        window.saveViewShot(shotPath);

    out << "ESCANEO: " << scanned.size() << " bloques -> " << outPath << Qt::endl;
    for (const QString &line : scanned)
        out << "  " << line << Qt::endl;

    int target = splitIndex;
    if (target < 0) {
        target = 0;
        for (int i = 0; i < scanned.size(); ++i) {
            if (scanned.at(i).contains(QLatin1String("NICE"), Qt::CaseInsensitive)) {
                target = i;
                break;
            }
        }
    }
    if (target < 0 || target >= scanned.size()) {
        out << "FALLO: bloque fuera de rango" << Qt::endl;
        return 1;
    }
    if (!window.splitBlockNow(target)) {
        out << "FALLO: la separación no terminó" << Qt::endl;
        return 1;
    }

    const QStringList split = window.blockDump();
    const QString splitPath = outPath + QStringLiteral(".separado.txt");
    if (!writeBlocks(splitPath, split)) {
        out << "FALLO: no se pudo escribir " << splitPath << Qt::endl;
        return 1;
    }
    if (!shotPath.isEmpty())
        window.saveViewShot(shotPath + QStringLiteral(".separado.png"));

    out << "SEPARADO: " << split.size() << " bloques -> " << splitPath << Qt::endl;
    for (const QString &line : split)
        out << "  " << line << Qt::endl;
    return 0;
}

/// Normaliza una línea para comparar: espacios juntos y comillas curvas a
/// rectas. No cambia mayúsculas ni acentos: eso también es parte del acierto.
QString normalizeOcrText(const QString &text)
{
    QString result = text.simplified();
    result.replace(QChar(0x2019), QLatin1Char('\''));
    result.replace(QChar(0x2018), QLatin1Char('\''));
    result.replace(QChar(0x201C), QLatin1Char('"'));
    result.replace(QChar(0x201D), QLatin1Char('"'));
    return result;
}

/// Textos esperados de una imagen, leídos de `casos.txt`. Cada línea es
/// `archivo | texto esperado`; también vale un tabulador. Las líneas vacías y
/// las que empiezan por # se ignoran.
QVector<QPair<QString, QString>> loadOcrCases(const QString &casesPath, QString *error)
{
    QVector<QPair<QString, QString>> cases;
    QFile file(casesPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        *error = QObject::tr("No se pudo leer %1").arg(casesPath);
        return cases;
    }
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    while (!stream.atEnd()) {
        const QString line = stream.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        int separator = line.indexOf(QLatin1Char('|'));
        if (separator < 0)
            separator = line.indexOf(QLatin1Char('\t'));
        if (separator <= 0)
            continue;
        const QString image = line.left(separator).trimmed();
        const QString text = line.mid(separator + 1).trimmed();
        if (image.isEmpty() || text.isEmpty())
            continue;
        cases.append(qMakePair(image, text));
    }
    return cases;
}

/// Mide el acierto del OCR contra los textos esperados de `casos.txt`.
///
/// Cada texto esperado cuenta como encontrado si aparece en alguna región
/// leída, con o sin los espacios, porque el motor a veces separa una palabra en
/// trozos. El resultado es la nota de partida: sin esto, un cambio no se puede
/// llamar mejora.
int runOcrScore(const QString &directory, const QString &language)
{
    QTextStream out(stdout);
    const QDir folder(directory);
    QString casesError;
    const QVector<QPair<QString, QString>> cases =
        loadOcrCases(folder.filePath(QStringLiteral("casos.txt")), &casesError);
    if (cases.isEmpty()) {
        out << "Error: "
            << (casesError.isEmpty() ? QStringLiteral("casos.txt no tiene líneas válidas.")
                                     : casesError)
            << Qt::endl;
        return 2;
    }

    et::PluginManager manager;
    manager.loadFromDirectory(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));
    et::IOcrProvider *provider = manager.ocrProvider(QStringLiteral("onnx-ocr"));
    if (!provider) {
        out << "Error: no se cargó el plugin de OCR." << Qt::endl;
        return 2;
    }

    QStringList images;
    QHash<QString, QStringList> expected;
    for (const auto &entry : cases) {
        if (!expected.contains(entry.first))
            images.append(entry.first);
        expected[entry.first].append(entry.second);
    }

    int total = 0;
    int found = 0;
    for (const QString &name : images) {
        const QStringList wanted = expected.value(name);
        total += wanted.size();
        const QString path = QFileInfo(name).isAbsolute() ? name : folder.filePath(name);
        const QImage image = et::loadImageFile(path);
        if (image.isNull()) {
            out << "FALTA IMAGEN: " << path << Qt::endl;
            continue;
        }

        et::OcrRequest request;
        request.image = image;
        request.language = language;
        const et::OcrResponse response = provider->detect(request);
        if (!response.ok) {
            out << "ERROR " << name << ": " << response.error << Qt::endl;
            continue;
        }

        QString haystack;
        for (const et::DetectedRegion &region : response.regions)
            haystack += normalizeOcrText(region.text) + QLatin1Char('\n');
        QString flat = haystack;
        flat.remove(QLatin1Char(' '));

        int hits = 0;
        QStringList missing;
        for (const QString &text : wanted) {
            const QString normalized = normalizeOcrText(text);
            QString normalizedFlat = normalized;
            normalizedFlat.remove(QLatin1Char(' '));
            if ((!normalized.isEmpty() && haystack.contains(normalized))
                || (!normalizedFlat.isEmpty() && flat.contains(normalizedFlat))) {
                ++hits;
            } else {
                missing.append(text);
            }
        }
        found += hits;
        out << "IMAGEN: " << name << "  " << hits << "/" << wanted.size() << "  ("
            << response.regions.size() << " líneas, "
            << et::groupLinesIntoBlocks(response.regions).size() << " bloques)" << Qt::endl;
        for (const QString &text : missing)
            out << "  FALTA: " << text << Qt::endl;
    }

    const int percentage = total > 0 ? found * 100 / total : 0;
    out << "TOTAL: " << found << "/" << total << " textos (" << percentage << " %) con idioma "
        << language << Qt::endl;
    return found == total ? 0 : 1;
}

/// Mide una pasada fría y otra desde caché sobre cada imagen. Sirve para
/// comparar fases (carga, detección, preproceso, inferencia, post-proceso) y
/// demostrar que la segunda pasada no repite el trabajo caro.
int runBench(const QStringList &paths, const QString &language)
{
    QTextStream out(stdout);
    et::PluginManager manager;
    manager.loadFromDirectory(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));

    et::IOcrProvider *provider = manager.ocrProvider(QStringLiteral("onnx-ocr"));
    if (!provider) {
        out << "Error: no se cargó el plugin de OCR." << Qt::endl;
        return 2;
    }

    bool allOk = true;
    for (const QString &path : paths) {
        const QImage image = et::loadImageFile(path);
        if (image.isNull()) {
            out << "Error: no se pudo abrir la imagen " << path << Qt::endl;
            allOk = false;
            continue;
        }

        et::OcrRequest request;
        request.image = image;
        request.language = language;

        const et::OcrResponse cold = provider->detect(request);
        const et::OcrResponse warm = provider->detect(request);

        QString coldText;
        QString warmText;
        for (const et::DetectedRegion &region : cold.regions)
            coldText += region.text + QLatin1Char('\n');
        for (const et::DetectedRegion &region : warm.regions)
            warmText += region.text + QLatin1Char('\n');

        out << "IMAGEN: " << QFileInfo(path).fileName() << " (" << image.width() << " x "
            << image.height() << " px)" << Qt::endl;
        out << QStringLiteral("  fria : carga %1 ms | deteccion %2 ms | preproceso %3 ms | "
                             "inferencia %4 ms | postproceso %5 ms | total %6 ms | "
                             "regiones %7 | cache=no")
                   .arg(cold.metrics.loadMs)
                   .arg(cold.metrics.detectMs)
                   .arg(cold.metrics.preprocessMs)
                   .arg(cold.metrics.inferenceMs)
                   .arg(cold.metrics.postprocessMs)
                   .arg(cold.metrics.totalMs)
                   .arg(cold.regions.size())
            << Qt::endl;
        out << QStringLiteral("  cache: total %1 ms | regiones %2 | cache=%3 | texto igual=%4")
                   .arg(warm.metrics.totalMs)
                   .arg(warm.regions.size())
                   .arg(warm.metrics.cacheHit ? QStringLiteral("si") : QStringLiteral("no"))
                   .arg(coldText == warmText ? QStringLiteral("si") : QStringLiteral("no"))
            << Qt::endl;

        if (!cold.ok || !warm.metrics.cacheHit || coldText != warmText)
            allOk = false;
    }
    return allOk ? 0 : 1;
}

/// Mide el comparador tipográfico sobre todas las imágenes dadas: OCR,
/// agrupación en bloques y puntuación de la primera línea de cada bloque. Con
/// la media y el reparto de notas se ve si el resultado es utilizable sin
/// abrir la interfaz.
int runFontBench(const QStringList &paths, const QString &language)
{
    QTextStream out(stdout);
    et::PluginManager manager;
    manager.loadFromDirectory(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));
    et::IFontMatcher *matcher = manager.fontMatcher(QStringLiteral("system-fonts"));
    if (!matcher) {
        out << "Error: falta el comparador tipográfico." << Qt::endl;
        return 2;
    }

    // La misma biblioteca que usa la ventana: carpeta propia y sitios activos.
    auto *fontHost = qobject_cast<et::IFontLibraryHost *>(dynamic_cast<QObject *>(matcher));
    QStringList libraryDirs = QSettings().value(QStringLiteral("fonts/libraryDirs")).toString()
                                  .split(QLatin1Char(';'), Qt::SkipEmptyParts);
    libraryDirs += et::onlineFontsDirectories(et::enabledFontProviders());
    QString libraryError;
    if (fontHost)
        fontHost->setExtraFontDirectories(libraryDirs, &libraryError);
    et::IOcrProvider *ocr = manager.ocrProvider(QStringLiteral("onnx-ocr"));
    if (!ocr) {
        out << "Error: falta el OCR." << Qt::endl;
        return 2;
    }

    int blocks = 0;
    int at60 = 0;
    int at70 = 0;
    int reliable = 0;
    double sum = 0.0;
    // Solo las líneas con texto suficiente permiten identificar una
    // tipografía: una palabra de dos letras no describe ninguna fuente.
    int identBlocks = 0;
    int ident60 = 0;
    int ident70 = 0;
    double identSum = 0.0;
    // Cada ruta puede ser una imagen o una carpeta: de una carpeta se toman
    // todas las imágenes, también las de sus subcarpetas.
    QStringList files;
    for (const QString &rawPath : paths) {
        const QFileInfo info(rawPath);
        if (info.isDir()) {
            QStringList found;
            QDirIterator it(rawPath,
                            {QStringLiteral("*.png"), QStringLiteral("*.jpg"),
                             QStringLiteral("*.jpeg"), QStringLiteral("*.webp")},
                            QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                found << it.next();
            found.sort(Qt::CaseInsensitive);
            files += found;
        } else {
            files << rawPath;
        }
    }
    for (const QString &path : files) {
        const QImage image = et::loadImageFile(path);
        if (image.isNull()) {
            out << "FALTA IMAGEN: " << path << Qt::endl;
            continue;
        }
        et::OcrRequest request;
        request.image = image;
        request.language = language;
        const et::OcrResponse response = ocr->detect(request);
        if (!response.ok) {
            out << "ERROR OCR: " << path << ": " << response.error << Qt::endl;
            continue;
        }
        const QVector<et::DetectedRegion> &detected = response.regions;
        const QVector<et::DetectedRegion> grouped = et::groupLinesIntoBlocks(detected);
        out << "IMAGEN: " << QFileInfo(path).fileName() << "  lineas="
            << detected.size() << "  bloques=" << grouped.size() << Qt::endl;
        for (int i = 0; i < grouped.size(); ++i) {
            const et::DetectedRegion &block = grouped.at(i);
            // Dos muestras del bloque: la primera línea (la más limpia) y la
            // más larga (la más representativa). Se comparan las dos y se
            // queda la que da mejor nota; así una palabra suelta no hunde el
            // resultado de un globo con texto largo.
            const et::DetectedRegion *first = nullptr;
            QVector<const et::DetectedRegion *> lines;
            for (const et::DetectedRegion &region : detected) {
                if (region.vertical || region.text.trimmed().isEmpty())
                    continue;
                const QRectF overlap = region.rect.normalized().intersected(block.rect.normalized());
                if (overlap.width() * overlap.height()
                    < region.rect.width() * region.rect.height() * 0.8)
                    continue;
                if (!first || region.rect.top() < first->rect.top())
                    first = &region;
                lines.append(&region);
            }
            if (lines.isEmpty())
                continue;
            // Hasta tres muestras: las dos más largas y la primera del bloque.
            std::sort(lines.begin(), lines.end(),
                      [](const et::DetectedRegion *a, const et::DetectedRegion *b) {
                          return a->text.trimmed().size() > b->text.trimmed().size();
                      });
            QVector<const et::DetectedRegion *> samples;
            for (int s = 0; s < lines.size() && samples.size() < 3; ++s)
                samples.append(lines.at(s));
            if (first && !samples.contains(first))
                samples.append(first);
            et::FontMatchResponse result;
            const et::DetectedRegion *line = nullptr;
            for (const et::DetectedRegion *sample : samples) {
                const QRect crop = sample->rect.toAlignedRect().intersected(image.rect());
                // El bloque se endereza con su polígono antes de comparar: si
                // no, un rótulo ladeado se puntúa como una forma torcida.
                const QImage sampleCrop =
                    et::cropBlockRegion(image, sample->rect, sample->polygon, 0);
                if (crop.width() < 8 || crop.height() < 8 || sampleCrop.width() < 8
                    || sampleCrop.height() < 8)
                    continue;
                et::FontMatchRequest match;
                match.crop = sampleCrop;
                if (qEnvironmentVariableIsSet("ET_FONT_BENCH_DUMP"))
                    match.crop.save(QDir::tempPath()
                                    + QStringLiteral("/bench-crop-%1-%2.png")
                                          .arg(i + 1)
                                          .arg(samples.indexOf(sample) + 1));
                match.text = sample->text.trimmed();
                const et::FontMatchResponse attempt = matcher->match(match);
                const double attemptScore = attempt.candidates.isEmpty()
                                                ? 0.0
                                                : attempt.candidates.first().score;
                const double bestScore = result.candidates.isEmpty()
                                             ? -1.0
                                             : result.candidates.first().score;
                if (qEnvironmentVariableIsSet("ET_FONT_BENCH_DEBUG"))
                    out << "  MUESTRA " << crop.x() << "," << crop.y() << " "
                        << crop.width() << "x" << crop.height() << " "
                        << qRound(attemptScore * 100)
                        << "% | " << sample->text.trimmed() << Qt::endl;
                if (attemptScore > bestScore) {
                    result = attempt;
                    line = sample;
                }
            }
            if (!line)
                continue;
            const double score = result.candidates.isEmpty()
                                     ? 0.0
                                     : result.candidates.first().score;
            const QString family = result.candidates.isEmpty()
                                       ? QStringLiteral("(sin candidata)")
                                       : result.candidates.first().family;
            const bool usable = !result.candidates.isEmpty()
                                && result.candidates.first().reliable;
            ++blocks;
            sum += score;
            if (score >= 0.60)
                ++at60;
            if (score >= 0.70)
                ++at70;
            if (usable)
                ++reliable;
            QString text = line->text.trimmed();
            // "8 letras" son letras, no caracteres: "THE HOG'" tiene 8 signos
            // pero 6 letras y no describe una tipografía.
            const int fullLength = std::count_if(
                text.cbegin(), text.cend(), [](QChar c) { return c.isLetter(); });
            if (text.size() > 42)
                text = text.left(39) + QStringLiteral("...");
            if (fullLength >= 8) {
                ++identBlocks;
                identSum += score;
                if (score >= 0.60)
                    ++ident60;
                if (score >= 0.70)
                    ++ident70;
            }
            out << QStringLiteral("  %1. %2% %3%4 | %5")
                       .arg(i + 1)
                       .arg(qRound(score * 100))
                       .arg(family)
                       .arg(usable ? QStringLiteral(" fiable") : QString())
                       .arg(text)
                << Qt::endl;
        }
    }
    const double average = blocks > 0 ? sum / blocks : 0.0;
    out << QStringLiteral("TOTAL: %1 bloques | media %2% | >=60%: %3 | >=70%: %4 | fiables: %5")
               .arg(blocks)
               .arg(qRound(average * 100))
               .arg(at60)
               .arg(at70)
               .arg(reliable)
        << Qt::endl;
    const double identAverage = identBlocks > 0 ? identSum / identBlocks : 0.0;
    out << QStringLiteral("UTILIZABLES (>=8 letras): %1 bloques | media %2% | >=60%: %3 | >=70%: %4")
               .arg(identBlocks)
               .arg(qRound(identAverage * 100))
               .arg(ident60)
               .arg(ident70)
        << Qt::endl;
    return 0;
}

/// Compara un recorte concreto con las fuentes instaladas y muestra las
/// candidatas con su puntuación. Sirve para comprobar el comparador sin abrir
/// la interfaz y para diagnosticar recortes que no devuelven alternativas.
int runFontMatch(const QString &path, const QRect &crop, const QString &text)
{
    QTextStream out(stdout);
    et::PluginManager manager;
    manager.loadFromDirectory(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));

    et::IFontMatcher *matcher = manager.fontMatcher(QStringLiteral("system-fonts"));
    if (!matcher) {
        out << "Error: no se cargó el comparador tipográfico (system-fonts)." << Qt::endl;
        for (const QString &diagnostic : manager.diagnostics())
            out << "  " << diagnostic << Qt::endl;
        return 2;
    }
    // Misma biblioteca que la ventana: sin esto el diagnóstico no ve la
    // carpeta del usuario ni las fuentes en línea.
    if (auto *host = qobject_cast<et::IFontLibraryHost *>(dynamic_cast<QObject *>(matcher))) {
        QStringList dirs = QSettings().value(QStringLiteral("fonts/libraryDirs")).toString()
                               .split(QLatin1Char(';'), Qt::SkipEmptyParts);
        dirs += et::onlineFontsDirectories(et::enabledFontProviders());
        QString error;
        host->setExtraFontDirectories(dirs, &error);
    }

    const QImage image = et::loadImageFile(path);
    if (image.isNull()) {
        out << "Error: no se pudo abrir la imagen " << path << Qt::endl;
        return 2;
    }
    const QRect area = crop.intersected(image.rect());
    if (area.isEmpty()) {
        out << "Error: el recorte no es válido para esta imagen." << Qt::endl;
        return 2;
    }

    et::FontMatchRequest request;
    request.crop = image.copy(area);
    request.text = text;
    const et::FontMatchResponse response = matcher->match(request);
    if (!response.ok) {
        out << "Error del comparador: " << response.error << Qt::endl;
        return 1;
    }

    out << "RECORTE: " << area.width() << "x" << area.height() << " en " << area.x() << ","
        << area.y() << Qt::endl;
    out << "TEXTO: " << text << Qt::endl;
    if (response.candidates.isEmpty()) {
        out << "SIN COINCIDENCIA: ninguna fuente instalada alcanza el mínimo." << Qt::endl;
    } else if (!response.candidates.first().reliable) {
        out << "SIN COINCIDENCIA FIABLE: las más cercanas no alcanzan el umbral."
            << Qt::endl;
    }
    for (const et::FontCandidate &candidate : response.candidates)
        out << "  " << candidate.family << "  " << qRound(candidate.score * 100) << "%"
            << (candidate.reliable ? "" : " (no fiable)") << Qt::endl;
    return 0;
}

/// Busca un equivalente de estilo en el alfabeto del idioma de destino. Sirve
/// para comprobar la búsqueda entre abecedarios sin abrir la interfaz.
int runFontCross(const QString &path, const QRect &crop, const QString &language,
                 const QString &targetText, bool vertical)
{
    QTextStream out(stdout);
    et::PluginManager manager;
    manager.loadFromDirectory(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));
    et::IFontMatcher *matcher = manager.fontMatcher(QStringLiteral("system-fonts"));
    if (!matcher) {
        out << "Error: no se cargó el comparador tipográfico (system-fonts)." << Qt::endl;
        for (const QString &diagnostic : manager.diagnostics())
            out << "  " << diagnostic << Qt::endl;
        return 2;
    }
    // Misma biblioteca que la ventana: carpeta propia y fuentes en línea.
    if (auto *host = qobject_cast<et::IFontLibraryHost *>(dynamic_cast<QObject *>(matcher))) {
        QStringList dirs = QSettings().value(QStringLiteral("fonts/libraryDirs")).toString()
                               .split(QLatin1Char(';'), Qt::SkipEmptyParts);
        dirs += et::onlineFontsDirectories(et::enabledFontProviders());
        QString error;
        host->setExtraFontDirectories(dirs, &error);
    }
    const QImage image = et::loadImageFile(path);
    if (image.isNull()) {
        out << "Error: no se pudo abrir la imagen " << path << Qt::endl;
        return 2;
    }
    const QRect area = crop.intersected(image.rect());
    if (area.isEmpty()) {
        out << "Error: el recorte no es válido para esta imagen." << Qt::endl;
        return 2;
    }
    et::FontMatchRequest request;
    request.crop = image.copy(area);
    request.vertical = vertical;
    request.crossScript = true;
    request.targetLanguage = language;
    request.targetText = targetText;
    const et::FontMatchResponse response = matcher->match(request);
    if (!response.ok) {
        out << "Error del comparador: " << response.error << Qt::endl;
        return 1;
    }
    out << "RECORTE: " << area.width() << "x" << area.height() << " en " << area.x() << ","
        << area.y() << (vertical ? " (vertical)" : "") << Qt::endl;
    out << "IDIOMA DESTINO: " << language << Qt::endl;
    out << "TEXTO DESTINO: "
        << (targetText.isEmpty() ? QStringLiteral("(muestra del idioma)") : targetText)
        << Qt::endl;
    if (response.candidates.isEmpty())
        out << "SIN EQUIVALENTES: ninguna fuente latina encaja con este estilo." << Qt::endl;
    for (const et::FontCandidate &candidate : response.candidates)
        out << "  " << candidate.family << "  " << qRound(candidate.score * 100) << "%"
            << (candidate.reliable ? "" : " (parecido bajo)") << Qt::endl;
    return 0;
}

/// Comprobación sin pantalla de la cancelación: el botón existe, se activa
/// durante el OCR, la cancelación deja la ventana cerrable y el cierre no se
/// bloquea. Devuelve 0 si todo se cumplió.
int checkCancelUi(const QString &imagePath)
{
    QTextStream out(stdout);
    MainWindow window;
    window.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    auto *cancel = window.findChild<QPushButton *>(QStringLiteral("cancelButton"));
    if (!cancel) {
        out << "FALLO: no existe el botón Cancelar" << Qt::endl;
        return 1;
    }
    if (cancel->isEnabled()) {
        out << "FALLO: Cancelar está activo sin trabajo en curso" << Qt::endl;
        return 1;
    }

    window.openPath(imagePath);
    QMetaObject::invokeMethod(&window, "runDetection");

    QElapsedTimer timer;
    timer.start();
    while (!cancel->isEnabled() && window.isBusy() && timer.elapsed() < 30000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    if (!cancel->isEnabled()) {
        out << "FALLO: Cancelar no se activó durante el OCR" << Qt::endl;
        return 1;
    }
    out << "OK: Cancelar activo durante el OCR" << Qt::endl;
    cancel->click();

    timer.restart();
    while (window.isBusy() && timer.elapsed() < 30000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    if (window.isBusy()) {
        out << "FALLO: la cancelación no terminó" << Qt::endl;
        return 1;
    }
    out << "OK: trabajo detenido tras cancelar" << Qt::endl;

    const bool closed = window.close();
    QCoreApplication::processEvents();
    if (!closed || window.isVisible()) {
        out << "FALLO: la ventana no se cerró tras cancelar" << Qt::endl;
        return 1;
    }
    out << "OK: ventana cerrada tras la cancelación" << Qt::endl;
    return 0;
}

/// Abre la ventana real, detecta el texto, pide las candidatas de un bloque y
/// guarda una captura. Sirve para revisar la lista tal y como se dibuja.
/// Comprueba el arrastre por la vía real de la ventana: manda un evento de
/// soltar con el archivo y mira si la ventana lo abrió.
int checkDrop(const QString &path)
{
    QTextStream out(stdout);
    MainWindow window;
    window.resize(1200, 800);
    window.show();

    auto *mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath())});
    QDragEnterEvent enter(QPoint(60, 60), Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    QDragMoveEvent move(QPoint(60, 60), Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &move);
    QDropEvent event(QPointF(60, 60), Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &event);

    const QString title = window.windowTitle();
    const bool loaded = title.contains(QFileInfo(path).fileName());
    out << "SUELTA: cargada=" << (loaded ? 1 : 0) << " titulo=" << title << Qt::endl;
    delete mime;
    return loaded ? 0 : 1;
}

/// Captura de la ventana vacía: sirve para revisar el rediseño y el aviso de
/// arrastrar sin abrir ninguna imagen.
/// Dibuja el widget en una imagen de su tamaño lógico. Así la captura no
/// depende del factor de escala del sistema y se puede revisar a 1:1.
QImage grabWidget(QWidget *widget)
{
    QImage image(widget->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    widget->render(&image);
    return image;
}

int shootWindow(const QString &outPath, const QSize &size)
{
    QTextStream out(stdout);
    MainWindow window;
    window.resize(size);
    window.show();
    // El layout de los docks necesita varias vueltas antes de estar estable.
    for (int pass = 0; pass < 6; ++pass)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    const QImage shot = grabWidget(&window);
    if (!shot.save(outPath)) {
        out << "FALLO: no se pudo guardar " << outPath << Qt::endl;
        return 1;
    }
    const QFont uiFont = window.font();
    out << "FUENTE: " << uiFont.family() << " " << uiFont.pointSizeF() << " pt peso="
        << int(uiFont.weight()) << " negrita=" << (uiFont.bold() ? "si" : "no") << Qt::endl;
    out << "VENTANA: " << shot.width() << "x" << shot.height() << " en " << outPath << Qt::endl;
    return 0;
}

/// Ventana con una imagen y un bloque elegido, sin abrir el panel de
/// tipografías. Sirve para revisar el tamaño mínimo sin que el panel apriete
/// el resto de la ventana.
int shootImageWindow(const QString &imagePath, int blockIndex, const QString &outPath,
                     const QSize &size)
{
    QTextStream out(stdout);
    MainWindow window;
    window.resize(size);
    window.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    window.openPath(imagePath);
    if (!window.scanNow()) {
        out << "FALLO: la detección no terminó" << Qt::endl;
        return 1;
    }
    if (auto *list = window.findChild<QListWidget *>()) {
        if (blockIndex >= 0 && blockIndex < list->count())
            list->setCurrentRow(blockIndex);
    }
    // Este modo enseña la ventana sin el panel de tipografías.
    if (auto *panel = window.findChild<QWidget *>(QStringLiteral("fontsPanel")))
        panel->hide();
    for (int pass = 0; pass < 5; ++pass)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    const QImage shot = grabWidget(&window);
    if (!shot.save(outPath)) {
        out << "FALLO: no se pudo guardar " << outPath << Qt::endl;
        return 1;
    }
    out << "VENTANA: " << shot.width() << "x" << shot.height() << " bloques="
        << window.blockDump().size() << " en " << outPath << Qt::endl;
    window.close();
    return 0;
}

/// Ventana real con texto leído por el OCR de verdad: detecta, pide las
/// candidatas tipográficas y pulsa «Leer» sobre el bloque. Si la traducción no
/// llega, cierra el aviso y deja el marco vacío; el texto nunca se inventa.
int shootReadWindow(const QString &imagePath, int blockIndex, const QString &outPath,
                    const QSize &size)
{
    QTextStream out(stdout);
    MainWindow window;
    window.resize(size);
    window.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    window.openPath(imagePath);
    if (!window.scanNow()) {
        out << "FALLO: la detección no terminó" << Qt::endl;
        return 1;
    }

    // Mismo camino que «Sugerir tipografía»: abre el panel y lo rellena.
    // Con KOMA_SHOT_HIDE_FONTS se oculta el panel después, para una captura
    // de imagen + lectura sin repetir la comparación tipográfica.
    const bool hideFonts = qEnvironmentVariableIsSet("KOMA_SHOT_HIDE_FONTS");
    QElapsedTimer timer;
    if (!hideFonts) {
        window.checkBlock(blockIndex);
        timer.start();
        while (window.isBusy() && timer.elapsed() < 180000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        if (window.isBusy()) {
            out << "FALLO: la comparación no terminó" << Qt::endl;
            return 1;
        }
    }

    // Acción «Leer» del bloque seleccionado: OCR real sobre el recorte.
    window.readBlockForShot(blockIndex);
    timer.restart();
    while (window.isBusy() && timer.elapsed() < 120000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    if (window.isBusy()) {
        out << "FALLO: la lectura no terminó" << Qt::endl;
        return 1;
    }

    // Traducción real. Sin clave o sin red el plugin falla y la app abre un
    // aviso modal: un temporizador lo cierra y guarda su texto para la prueba.
    QString serviceError;
    QTimer modalCloser;
    QObject::connect(&modalCloser, &QTimer::timeout, [&serviceError]() {
        if (auto *modal = QApplication::activeModalWidget()) {
            if (auto *box = qobject_cast<QMessageBox *>(modal))
                serviceError = box->text();
            modal->close();
        }
    });
    modalCloser.start(200);
    window.translateSelectedForShot();
    timer.restart();
    while (window.isBusy() && timer.elapsed() < 45000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    modalCloser.stop();
    if (auto *modal = QApplication::activeModalWidget())
        modal->close();

    if (hideFonts) {
        if (auto *panel = window.findChild<QWidget *>(QStringLiteral("fontsPanel")))
            panel->hide();
    }
    for (int pass = 0; pass < 10; ++pass)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    auto *transcription = window.findChild<QTextEdit *>(QStringLiteral("transcriptionEdit"));
    auto *translation = window.findChild<QTextEdit *>(QStringLiteral("translationEdit"));
    out << "MINIMO: " << window.minimumSizeHint().width() << "x"
        << window.minimumSizeHint().height() << " | ventana " << window.width() << "x"
        << window.height() << Qt::endl;
    if (transcription)
        out << "CAJA transcripcion: " << transcription->width() << "x"
            << transcription->height() << Qt::endl;
    if (translation)
        out << "CAJA traduccion: " << translation->width() << "x" << translation->height()
            << Qt::endl;
    if (transcription)
        out << "TRANSCRIPCION: " << transcription->toPlainText().simplified() << Qt::endl;
    if (translation)
        out << "TRADUCCION: "
            << (translation->toPlainText().trimmed().isEmpty()
                    ? QStringLiteral("(vacia)")
                    : translation->toPlainText().simplified())
            << Qt::endl;
    if (!serviceError.isEmpty())
        out << "SERVICIO: " << serviceError.simplified() << Qt::endl;

    const QImage shot = grabWidget(&window);
    if (!shot.save(outPath)) {
        out << "FALLO: no se pudo guardar " << outPath << Qt::endl;
        return 1;
    }
    out << "VENTANA: " << shot.width() << "x" << shot.height() << " bloques="
        << window.blockDump().size() << " en " << outPath << Qt::endl;
    window.close();
    return 0;
}

/// Completa la biblioteca de fuentes en línea que ya usa la app. Cuenta las
/// disponibles y las nuevas; no toca las fuentes incluidas en el proyecto.
int runDownloadFonts()
{
    QTextStream out(stdout);
    QString error;
    int downloaded = 0;
    const int available = et::ensureOnlineFonts(et::onlineFontsDirectory(),
                                                et::enabledFontProviders(), &error, &downloaded);
    out << "FUENTES_EN_LINEA: disponibles=" << available << " nuevas=" << downloaded
        << " carpeta=" << et::onlineFontsDirectory() << Qt::endl;
    if (!error.isEmpty())
        out << "AVISO: " << error << Qt::endl;
    return available > 0 ? 0 : 1;
}

/// Lee y traduce el primer bloque de cada imagen de una carpeta. Deja una línea
/// por imagen con bloques, caracteres y los finales del texto y la traducción.
int runTextAudit(const QString &directory)
{
    QTextStream out(stdout);
    const QDir folder(directory);
    const QStringList files = folder.entryList(
        {QStringLiteral("*.png"), QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"),
         QStringLiteral("*.webp")},
        QDir::Files, QDir::Name);
    if (files.isEmpty()) {
        out << "FALLO: no hay imágenes en " << directory << Qt::endl;
        return 1;
    }

    int total = 0;
    int withText = 0;
    for (const QString &name : files) {
        MainWindow window;
        window.openPath(folder.filePath(name));
        if (!window.scanNow()) {
            out << "IMAGEN: " << name << " FALLO_ESCANEO" << Qt::endl;
            continue;
        }
        ++total;
        window.readBlockForShot(0);
        QElapsedTimer timer;
        timer.start();
        while (window.isBusy() && timer.elapsed() < 120000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

        QString serviceError;
        QTimer modalCloser;
        QObject::connect(&modalCloser, &QTimer::timeout, [&serviceError]() {
            if (auto *modal = QApplication::activeModalWidget()) {
                if (auto *box = qobject_cast<QMessageBox *>(modal))
                    serviceError = box->text();
                modal->close();
            }
        });
        modalCloser.start(200);
        window.translateSelectedForShot();
        timer.restart();
        while (window.isBusy() && timer.elapsed() < 45000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        modalCloser.stop();

        auto *transcription = window.findChild<QTextEdit *>(QStringLiteral("transcriptionEdit"));
        auto *translation = window.findChild<QTextEdit *>(QStringLiteral("translationEdit"));
        const QString text = transcription ? transcription->toPlainText().trimmed() : QString();
        const QString translated = translation ? translation->toPlainText().trimmed() : QString();
        if (!text.isEmpty() && !translated.isEmpty())
            ++withText;
        out << "IMAGEN: " << name << " bloques=" << window.blockDump().size()
            << " caracteres=" << text.size() << " traduccion=" << translated.size()
            << " fin=\"" << text.right(32) << "\" fin_trad=\"" << translated.right(32)
            << "\"";
        if (!serviceError.isEmpty())
            out << " servicio=\"" << serviceError.simplified() << "\"";
        out << Qt::endl;
    }
    out << "TOTAL: " << withText << "/" << total
        << " imágenes con transcripción y traducción" << Qt::endl;
    return withText == total ? 0 : 1;
}

/// Comprueba el ciclo real de Ajustes: abrir, cambiar OCR y traductor, OK,
/// reabrir, Cancelar y reiniciar. Después escanea una imagen de la carpeta A y
/// traduce el primer bloque para confirmar que la ruta sigue funcionando.
int runSettingsCheck(const QString &imagePath)
{
    QTextStream out(stdout);
    MainWindow window;
    window.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    auto comboOf = [](QWidget *root, const char *name) {
        return root->findChild<QComboBox *>(QString::fromLatin1(name));
    };
    auto selectData = [](QComboBox *combo, const QString &id) {
        if (!combo || id.isEmpty())
            return;
        const int index = combo->findData(id);
        if (index >= 0)
            combo->setCurrentIndex(index);
    };
    QString chosenOcr;
    QString chosenTranslation;

    // mode: 0 = Cancelar, 1 = Aceptar, 2 = Aplicar y después Cancelar. El 2
    // demuestra que Aplicar guarda y usa los valores sin cerrar el diálogo.
    auto runDialog = [&](int mode, const QString &ocrId, const QString &translationId,
                         const QString &sourceId = QStringLiteral("en"),
                         const QString &targetId = QStringLiteral("es")) {
        QTimer::singleShot(400, [&, mode, ocrId, translationId, sourceId, targetId]() {
            QWidget *dialog = QApplication::activeModalWidget();
            if (!dialog) {
                out << "FALLO: Ajustes no se abrió" << Qt::endl;
                return;
            }
            auto *ocr = comboOf(dialog, "settingsOcr");
            auto *translation = comboOf(dialog, "settingsTranslation");
            auto *source = comboOf(dialog, "settingsSource");
            auto *target = comboOf(dialog, "settingsTarget");
            if (!ocr || !translation || !source || !target) {
                out << "FALLO: faltan combos en Ajustes" << Qt::endl;
                return;
            }
            out << "DIALOGO_ANTES: ocr=" << ocr->currentData().toString()
                << " traductor=" << translation->currentData().toString()
                << " origen=" << source->currentData().toString()
                << " destino=" << target->currentData().toString() << Qt::endl;
            selectData(ocr, ocrId);
            if (translationId == QLatin1String("#next") && translation->count() > 1)
                translation->setCurrentIndex((translation->currentIndex() + 1)
                                             % translation->count());
            else
                selectData(translation, translationId);
            selectData(source, sourceId);
            selectData(target, targetId);
            chosenOcr = ocr->currentData().toString();
            chosenTranslation = translation->currentData().toString();
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            if (!buttons) {
                out << "FALLO: faltan los botones de Ajustes" << Qt::endl;
                return;
            }
            if (mode == 2) {
                auto *apply = dialog->findChild<QPushButton *>(QStringLiteral("settingsApply"));
                if (!apply) {
                    out << "FALLO: falta el botón Aplicar" << Qt::endl;
                    return;
                }
                apply->click();
                out << "TRAS_APLICAR: ocr=" << window.ocrProviderId()
                    << " traductor=" << window.translationProviderId()
                    << " origen=" << window.sourceLanguageId()
                    << " destino=" << window.targetLanguageId() << "; diálogo abierto="
                    << dialog->isVisible() << Qt::endl;
                buttons->button(QDialogButtonBox::Cancel)->click();
                return;
            }
            buttons->button(mode == 1 ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel)->click();
        });
        QMetaObject::invokeMethod(&window, "showSettings", Qt::DirectConnection);
    };

    out << "INICIAL: ocr=" << window.ocrProviderId()
        << " traductor=" << window.translationProviderId()
        << " exportador=" << window.exporterId() << Qt::endl;
    const QString initialOcr = window.ocrProviderId();
    const QString initialTranslation = window.translationProviderId();
    const QString otherOcr = initialOcr == QLatin1String("onnx-ocr")
        ? QStringLiteral("region-segmenter") : QStringLiteral("onnx-ocr");

    // 1. Cambiar OCR y traductor, pulsar Aplicar y luego Cancelar: los valores
    //    deben quedar aplicados aunque el diálogo se cierre con Cancelar.
    runDialog(2, otherOcr, QStringLiteral("#next"));
    // Cada motor tiene sus propios códigos de español: «es» en Google o DeepL,
    // «es-ES»/«es-MX» en Edge. Todos cuentan como español.
    auto isSpanish = [](const QString &code) {
        return code == QLatin1String("es") || code == QLatin1String("es-ES")
               || code == QLatin1String("es-MX");
    };
    // El cambio ya está aplicado y guardado; Cancelar solo cierra el diálogo.
    const bool applied = window.ocrProviderId() == chosenOcr
        && window.translationProviderId() == chosenTranslation
        && chosenTranslation != initialTranslation
        && window.sourceLanguageId() == QLatin1String("en")
        && isSpanish(window.targetLanguageId());
    out << "TRAS_APLICAR_CANCELAR: ocr=" << window.ocrProviderId()
        << " traductor=" << window.translationProviderId()
        << " origen=" << window.sourceLanguageId()
        << " destino=" << window.targetLanguageId() << " -> "
        << (applied ? "OK" : "FALLA") << Qt::endl;

    // 2. Reabrir: debe mostrar lo aplicado; Cancelar no cambia nada.
    runDialog(0, QString(), QString());
    const bool cancelled = window.ocrProviderId() == chosenOcr
        && window.translationProviderId() == chosenTranslation;
    out << "TRAS_CANCELAR: ocr=" << window.ocrProviderId()
        << " traductor=" << window.translationProviderId() << " -> "
        << (cancelled ? "SIN CAMBIOS" : "FALLA") << Qt::endl;

    // 3. Reinicio: otra ventana lee los ajustes guardados.
    bool persisted = false;
    {
        MainWindow restarted;
        restarted.show();
        QCoreApplication::processEvents();
        persisted = restarted.ocrProviderId() == chosenOcr
            && restarted.translationProviderId() == chosenTranslation
            && restarted.sourceLanguageId() == QLatin1String("en")
            && isSpanish(restarted.targetLanguageId());
        out << "TRAS_REINICIO: ocr=" << restarted.ocrProviderId()
            << " traductor=" << restarted.translationProviderId()
            << " origen=" << restarted.sourceLanguageId()
            << " destino=" << restarted.targetLanguageId() << " -> "
            << (persisted ? "OK" : "FALLA") << Qt::endl;
    }

    // 4. Volver al OCR con modelo y al traductor inicial para el escaneo real.
    runDialog(1, QStringLiteral("onnx-ocr"), initialTranslation,
              QStringLiteral("auto"), QStringLiteral("es"));
    out << "RESTAURADO: ocr=" << window.ocrProviderId()
        << " traductor=" << window.translationProviderId() << Qt::endl;

    // 5. Escaneo real de una imagen de la carpeta A, lectura y traducción.
    window.openPath(imagePath);
    if (!window.scanNow()) {
        out << "FALLO: el escaneo no terminó" << Qt::endl;
        return 1;
    }
    window.readBlockForShot(0);
    QElapsedTimer timer;
    timer.start();
    while (window.isBusy() && timer.elapsed() < 120000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    QString serviceError;
    QTimer modalCloser;
    QObject::connect(&modalCloser, &QTimer::timeout, [&serviceError]() {
        if (auto *modal = QApplication::activeModalWidget()) {
            if (auto *box = qobject_cast<QMessageBox *>(modal))
                serviceError = box->text();
            modal->close();
        }
    });
    modalCloser.start(200);
    window.translateSelectedForShot();
    timer.restart();
    while (window.isBusy() && timer.elapsed() < 45000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    modalCloser.stop();

    auto *transcription = window.findChild<QTextEdit *>(QStringLiteral("transcriptionEdit"));
    auto *translation = window.findChild<QTextEdit *>(QStringLiteral("translationEdit"));
    const QString text = transcription ? transcription->toPlainText().trimmed() : QString();
    const QString translated = translation ? translation->toPlainText().trimmed() : QString();
    out << "ESCANEO: bloque=" << window.blockDump().size() << " texto=" << text.size()
        << " traduccion=" << translated.size() << Qt::endl;
    if (!text.isEmpty())
        out << "TEXTO_FINAL: " << text.right(40) << Qt::endl;
    if (!translated.isEmpty())
        out << "TRAD_FINAL: " << translated.right(40) << Qt::endl;
    if (!serviceError.isEmpty())
        out << "SERVICIO: " << serviceError.simplified() << Qt::endl;

    const bool scanOk = text.size() > 80 && translated.size() > 80;
    const bool allOk = applied && cancelled && persisted && scanOk;
    out << "RESULTADO: " << (allOk ? "OK" : "FALLA") << Qt::endl;
    return allOk ? 0 : 1;
}

int shootFontList(const QString &imagePath, int blockIndex, const QString &outPath,
                  const QSize &size)
{
    QTextStream out(stdout);
    MainWindow window;
    // La ventana real, no una gigante: la lista tiene que caber a 1366 × 768.
    window.resize(size);
    window.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    window.openPath(imagePath);

    QMetaObject::invokeMethod(&window, "runDetection");
    QElapsedTimer timer;
    timer.start();
    while (window.isBusy() && timer.elapsed() < 120000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    if (window.isBusy()) {
        out << "FALLO: la detección no terminó" << Qt::endl;
        return 1;
    }

    auto *blocks = window.findChild<QListWidget *>();
    out << "VENTANA: imagen=" << window.windowTitle() << " bloques="
        << (blocks ? blocks->count() : -1) << Qt::endl;

    window.checkBlock(blockIndex);
    timer.restart();
    while (window.isBusy() && timer.elapsed() < 120000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    if (window.isBusy()) {
        out << "FALLO: la comparación no terminó" << Qt::endl;
        return 1;
    }
    for (int pass = 0; pass < 10; ++pass)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    auto *list = window.findChild<QWidget *>(QStringLiteral("fontList"));
    int rows = 0;
    if (list)
        rows = list->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly).size();

    const QImage shot = grabWidget(&window);
    if (!shot.save(outPath)) {
        out << "FALLO: no se pudo guardar " << outPath << Qt::endl;
        return 1;
    }
    out << "VENTANA: " << shot.width() << "x" << shot.height() << " filas=" << rows
        << " (original + " << (rows > 0 ? rows - 1 : 0) << " candidatas) en " << outPath
        << Qt::endl;
    window.close();
    return rows >= 6 ? 0 : 1;
}

/// Dibuja el diálogo de ajustes tal cual lo ve el usuario y lo guarda.
/// `tab` elige la pestaña: 0 General, 1 Tipografías.
/// Comprueba en la UI real (Ajustes → Tipografías) que FontSpace aparece en la
/// lista de sitios, se puede marcar/desmarcar y que el estado persiste al
/// pulsar Aceptar (el mismo camino que usa el usuario). Deja capturas del
/// diálogo desplazado hasta FontSpace. Uso: --font-provider-check <carpeta>.
int runFontProviderCheck(const QString &outDir)
{
    QTextStream out(stdout);
    QDir().mkpath(outDir);
    MainWindow window;
    window.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    const QStringList original = et::enabledFontProviders();
    const bool originalChecked = original.contains(QStringLiteral("fontspace"));
    out << "FONTSPACE_UI_INICIAL: activo=" << (originalChecked ? 1 : 0) << " total="
        << original.size() << Qt::endl;

    struct Probe {
        QString tabInfo = QStringLiteral("(sin pestanas)");
        bool found = false;
        bool visible = false;
        bool enabled = false;
        bool checkable = false;
        bool before = false;
        bool after = false;
        QString text;
        QString state = QStringLiteral("FALLO");
    };
    const auto openDialog = [&](bool toggle, const QString &shotName) {
        Probe probe;
        QTimer::singleShot(350, [&]() {
            QWidget *dialog = QApplication::activeModalWidget();
            if (!dialog) {
                probe.state = QStringLiteral("SIN_DIALOGO");
                return;
            }
            QScrollArea *area = nullptr;
            if (auto *tabs = dialog->findChild<QTabWidget *>()) {
                // La pestaña se busca por título: cada build puede ordenar las
                // pestañas de Ajustes de forma distinta.
                for (int t = 0; t < tabs->count(); ++t) {
                    const QString title = tabs->tabText(t).toLower();
                    if (title.contains(QStringLiteral("tipograf"))
                        || title.contains(QStringLiteral("typograph"))) {
                        tabs->setCurrentIndex(t); // Ajustes → Tipografías
                        break;
                    }
                }
                QCoreApplication::processEvents();
                area = qobject_cast<QScrollArea *>(tabs->currentWidget());
                probe.tabInfo = QStringLiteral("pestana=%1/%2 titulo=\"%3\"")
                                    .arg(tabs->currentIndex() + 1)
                                    .arg(tabs->count())
                                    .arg(tabs->tabText(tabs->currentIndex()));
            }
            if (!area)
                area = dialog->findChild<QScrollArea *>();
            QCheckBox *target = nullptr;
            for (QCheckBox *check : dialog->findChildren<QCheckBox *>()) {
                if (check->property("providerId").toString() == QLatin1String("fontspace")) {
                    target = check;
                    break;
                }
            }
            if (area && target) {
                area->ensureWidgetVisible(target);
                area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
                QCoreApplication::processEvents();
            }
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            if (!target || !buttons) {
                probe.state = target ? QStringLiteral("SIN_BOTONES")
                                     : QStringLiteral("SIN_CASILLA");
                if (buttons)
                    buttons->button(QDialogButtonBox::Cancel)->click();
                return;
            }
            probe.found = true;
            probe.text = target->text();
            // Visible de verdad: dentro del área visible tras el desplazamiento.
            probe.visible = target->isVisible() && !target->visibleRegion().isEmpty();
            probe.enabled = target->isEnabled();
            probe.checkable = target->isCheckable();
            probe.before = target->isChecked();
            probe.after = probe.before;
            if (!shotName.isEmpty())
                grabWidget(dialog).save(outDir + QLatin1Char('/') + shotName + QStringLiteral(".png"));
            if (toggle) {
                target->click(); // mismo efecto que pulsar la casilla
                QCoreApplication::processEvents();
                probe.after = target->isChecked();
                if (!shotName.isEmpty())
                    grabWidget(dialog).save(outDir + QLatin1Char('/') + shotName
                                            + QStringLiteral("-cambiada.png"));
            }
            buttons->button(QDialogButtonBox::Ok)->click();
            probe.state = QStringLiteral("OK");
        });
        QMetaObject::invokeMethod(&window, "showSettings", Qt::DirectConnection);
        QCoreApplication::processEvents();
        return probe;
    };

    // 1. Abrir, desplazar hasta FontSpace y cambiar la casilla con Aceptar.
    const Probe toggle = openDialog(true, QStringLiteral("ajustes-tipografias-fontspace"));
    const bool wanted = !originalChecked;
    const QStringList afterToggle = et::enabledFontProviders();
    const bool persistedToggle = afterToggle.contains(QStringLiteral("fontspace")) == wanted;
    out << "FONTSPACE_UI_PESTANA: " << toggle.tabInfo << Qt::endl;
    out << "FONTSPACE_UI: encontrada=" << (toggle.found ? 1 : 0)
        << " visible=" << (toggle.visible ? 1 : 0)
        << " habilitada=" << (toggle.enabled ? 1 : 0)
        << " marcable=" << (toggle.checkable ? 1 : 0)
        << " texto=\"" << toggle.text << "\" antes=" << (toggle.before ? 1 : 0)
        << " despues=" << (toggle.after ? 1 : 0)
        << " estado=" << toggle.state << Qt::endl;
    out << "FONTSPACE_PERSISTE_CAMBIO: esperado=" << (wanted ? 1 : 0)
        << " guardado=" << (afterToggle.contains(QStringLiteral("fontspace")) ? 1 : 0)
        << " -> " << (persistedToggle ? "OK" : "FALLA") << Qt::endl;

    // 2. Otra ventana (reinicio) lee el ajuste guardado y la casilla sale así.
    bool persistedRestart = false;
    {
        MainWindow restarted;
        restarted.show();
        QCoreApplication::processEvents();
        persistedRestart = et::enabledFontProviders().contains(QStringLiteral("fontspace")) == wanted;
    }
    out << "FONTSPACE_PERSISTE_REINICIO: " << (persistedRestart ? "OK" : "FALLA") << Qt::endl;

    // 3. Abrir de nuevo: la casilla debe reflejar el estado guardado.
    const Probe reopened = openDialog(false, QStringLiteral("ajustes-tipografias-fontspace-reabierto"));
    const bool shownSaved = reopened.found && reopened.visible && reopened.before == wanted;
    out << "FONTSPACE_REABIERTO: visible=" << (reopened.visible ? 1 : 0)
        << " marcada=" << (reopened.before ? 1 : 0) << " -> "
        << (shownSaved ? "OK" : "FALLA") << Qt::endl;

    // 4. Deshacer: volver al estado original por la misma UI y comprobarlo.
    if (reopened.before != originalChecked) {
        openDialog(true, QString());
        const QStringList restored = et::enabledFontProviders();
        out << "FONTSPACE_RESTAURADO: activo="
            << (restored.contains(QStringLiteral("fontspace")) ? 1 : 0) << " -> "
            << (restored.contains(QStringLiteral("fontspace")) == originalChecked ? "OK" : "FALLA")
            << Qt::endl;
    } else {
        out << "FONTSPACE_RESTAURADO: sin cambios -> OK" << Qt::endl;
    }

    const bool ok = toggle.found && toggle.visible && toggle.enabled && toggle.checkable
        && toggle.after != toggle.before && toggle.state == QLatin1String("OK")
        && persistedToggle && persistedRestart && shownSaved;
    out << "FONTSPACE_UI_RESULTADO: " << (ok ? "OK" : "FALLA") << Qt::endl;
    return ok ? 0 : 1;
}

int shootSettings(const QString &outPath, int tab)
{
    QTextStream out(stdout);
    MainWindow window;
    // Con los traductores reales el desplegable no sale vacío.
    et::PluginManager manager;
    manager.loadFromDirectory(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));
    ProviderSetup setup;
    for (et::IOcrProvider *provider : manager.ocrProviders()) {
        setup.ocrProviders.append({provider->id(), provider->displayName()});
        if (setup.ocrId.isEmpty()) {
            setup.ocrId = provider->id();
            for (const QString &code : provider->languages())
                setup.ocrLanguages.append({code, code});
        }
    }
    for (et::ITextExporter *exporter : manager.exporters())
        setup.exporters.append({exporter->id(), exporter->displayName()});
    et::ITranslationProvider *translation = manager.translationProvider(QStringLiteral("deepl"));
    if (!translation && !manager.translationProviders().isEmpty())
        translation = manager.translationProviders().first();
    if (translation) {
        for (const QString &code : translation->languages()) {
            if (code != QLatin1String("auto"))
                setup.targetLanguages.append({code, languageDisplayName(code)});
            setup.sourceLanguages.append({code, languageDisplayName(code)});
        }
    }
    setup.ocrLanguage = setup.ocrLanguages.isEmpty() ? QString() : setup.ocrLanguages.first().id;
    setup.sourceLanguage = QStringLiteral("auto");
    setup.targetLanguage = QStringLiteral("es");
    SettingsDialog dialog(&window, manager.translationProviders(), QStringLiteral("deepl"), setup);
    dialog.show();
    QCoreApplication::processEvents();
    if (auto *tabs = dialog.findChild<QTabWidget *>()) {
        if (tab > 0 && tab < tabs->count())
            tabs->setCurrentIndex(tab);
        QCoreApplication::processEvents();
    }
    const QImage shot = grabWidget(&dialog);
    if (!shot.save(outPath)) {
        out << "FALLO: no se pudo guardar " << outPath << Qt::endl;
        return 1;
    }
    out << "AJUSTES: " << shot.width() << "x" << shot.height() << " (ventana "
        << dialog.width() << "x" << dialog.height() << ") en " << outPath << Qt::endl;
    dialog.close();
    return 0;
}

/// Recorre el paso de tipografía por la vía real de la app —ajustes de la
/// ventana, comparador cargado y lista de candidatas dibujada— y escribe esa
/// lista tal cual, con el tiempo del paso. No abre ventana visible.
int dumpAppFonts(const QString &imagePath, int blockIndex, const QString &outPath)
{
    QTextStream out(stdout);
    MainWindow window;
    window.openPath(imagePath);

    QElapsedTimer timer;
    timer.start();
    QMetaObject::invokeMethod(&window, "runDetection");
    while (window.isBusy() && timer.elapsed() < 180000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    if (window.isBusy()) {
        out << "FALLO: la detección no terminó" << Qt::endl;
        return 1;
    }

    timer.restart();
    window.checkBlock(blockIndex);
    while (window.isBusy() && timer.elapsed() < 300000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    if (window.isBusy()) {
        out << "FALLO: la comparación no terminó" << Qt::endl;
        return 1;
    }
    const qint64 elapsed = timer.elapsed();
    for (int pass = 0; pass < 10; ++pass)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    const QStringList rows = window.fontListEntries();
    QFile file(outPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        out << "FALLO: no se pudo escribir " << outPath << Qt::endl;
        return 1;
    }
    QTextStream stream(&file);
    stream << "bloque=" << blockIndex << " ms=" << elapsed << " filas=" << rows.size() << "\n";
    for (const QString &row : rows)
        stream << row << "\n";
    file.close();

    out << "APP: bloque " << blockIndex << " filas=" << rows.size() << " ms=" << elapsed
        << " -> " << outPath << Qt::endl;
    return rows.size() >= 6 ? 0 : 1;
}

} // namespace

void migrateSettings()
{
    QSettings oldSettings(QStringLiteral("EditorTrad"), QStringLiteral("EditorTrad"));
    QSettings komaSettings;
    if (oldSettings.allKeys().isEmpty() || !komaSettings.allKeys().isEmpty())
        return;

    for (const QString &key : oldSettings.allKeys())
        komaSettings.setValue(key, oldSettings.value(key));
    komaSettings.sync();
}

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    // La app es de ventana: al abrirla solo sale la ventana principal. Si se
    // pide un modo de línea de comandos desde una consola, se engancha a la
    // consola del padre para que se vea la salida. Con la salida redirigida
    // (tubería o archivo) no se toca nada.
    bool hasCliFlag = false;
    for (int i = 1; i < argc; ++i) {
        if (QString::fromLocal8Bit(argv[i]).startsWith(QLatin1String("--"))) {
            hasCliFlag = true;
            break;
        }
    }
    if (hasCliFlag) {
        const HANDLE outHandle = GetStdHandle(STD_OUTPUT_HANDLE);
        if ((outHandle == nullptr || outHandle == INVALID_HANDLE_VALUE)
            && AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE *stream = nullptr;
            freopen_s(&stream, "CONOUT$", "w", stdout);
            freopen_s(&stream, "CONOUT$", "w", stderr);
        }
    }
#endif
    bool headless = false;
    QString ocrPath;
    QString ocrLanguage = QStringLiteral("auto");
    int ocrAlternatives = 1;
    QString ocrScorePath;
    QString uiCheckPath;
    QString fontPath;
    QRect fontCrop;
    QString fontText;
    QString fontCrossPath;
    QRect fontCrossCrop;
    QString fontCrossLanguage;
    QString fontCrossText;
    bool fontCrossVertical = false;
    QStringList benchPaths;
    QStringList fontBenchPaths;
    QString shotImage;
    QString shotPath;
    QSize shotSize(1340, 700);
    int shotBlock = 0;
    QString imageShotImage;
    QString imageShotPath;
    QSize imageShotSize(1340, 700);
    int imageShotBlock = 0;
    QString settingsCheckImage;
    QString textAuditDir;
    bool downloadFonts = false;
    QString readShotImage;
    QString readShotPath;
    QSize readShotSize(1340, 700);
    int readShotBlock = 0;
    QString appFontsImage;
    QString appFontsPath;
    int appFontsBlock = 0;
    QString settingsShotPath;
    int settingsShotTab = 0;
    QString fontProviderCheckDir;
    QString windowShotPath;
    QSize windowShotSize(1340, 700);
    QString dropCheckPath;
    QString uiBlocksImage;
    QString uiBlocksPath;
    QString uiBlocksShot;
    int uiBlocksSplit = -1;
    for (int i = 1; i < argc; ++i) {
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (argument == QLatin1String("--ocr")) {
            headless = true;
            if (i + 1 < argc)
                ocrPath = QString::fromLocal8Bit(argv[i + 1]);
        } else if (argument == QLatin1String("--lang")) {
            // Idioma pedido al OCR: auto, en, es, ja, zh, ko o ru.
            if (i + 1 < argc)
                ocrLanguage = QString::fromLocal8Bit(argv[++i]);
        } else if (argument == QLatin1String("--ocr-alternatives")) {
            // Lecturas por línea que se piden al OCR: 1, 2 o 3.
            if (i + 1 < argc)
                ocrAlternatives = qBound(1, QString::fromLocal8Bit(argv[++i]).toInt(), 3);
        } else if (argument == QLatin1String("--ocr-score")) {
            headless = true;
            if (i + 1 < argc)
                ocrScorePath = QString::fromLocal8Bit(argv[++i]);
        } else if (argument == QLatin1String("--ui-check")) {
            headless = true;
            if (i + 1 < argc)
                uiCheckPath = QString::fromLocal8Bit(argv[i + 1]);
        } else if (argument == QLatin1String("--font-cross")) {
            // --font-cross imagen x y ancho alto idioma [--vertical] [texto destino]
            if (i + 6 < argc) {
                fontCrossPath = QString::fromLocal8Bit(argv[i + 1]);
                fontCrossCrop = QRect(QString::fromLocal8Bit(argv[i + 2]).toInt(),
                                      QString::fromLocal8Bit(argv[i + 3]).toInt(),
                                      QString::fromLocal8Bit(argv[i + 4]).toInt(),
                                      QString::fromLocal8Bit(argv[i + 5]).toInt());
                fontCrossLanguage = QString::fromLocal8Bit(argv[i + 6]);
                QStringList words;
                for (int j = i + 7; j < argc; ++j) {
                    if (QString::fromLocal8Bit(argv[j]) == QLatin1String("--vertical")) {
                        fontCrossVertical = true;
                        continue;
                    }
                    words.append(QString::fromLocal8Bit(argv[j]));
                }
                fontCrossText = words.join(QLatin1Char(' '));
                i = argc;
            }
        } else if (argument == QLatin1String("--font-match")) {
            if (i + 5 < argc) {
                fontPath = QString::fromLocal8Bit(argv[i + 1]);
                fontCrop = QRect(QString::fromLocal8Bit(argv[i + 2]).toInt(),
                                 QString::fromLocal8Bit(argv[i + 3]).toInt(),
                                 QString::fromLocal8Bit(argv[i + 4]).toInt(),
                                 QString::fromLocal8Bit(argv[i + 5]).toInt());
                QStringList words;
                for (int j = i + 6; j < argc; ++j)
                    words.append(QString::fromLocal8Bit(argv[j]));
                fontText = words.join(QLatin1Char(' '));
                i = argc;
            }
        } else if (argument == QLatin1String("--ui-shot")) {
            if (i + 3 < argc) {
                shotImage = QString::fromLocal8Bit(argv[i + 1]);
                shotBlock = QString::fromLocal8Bit(argv[i + 2]).toInt();
                shotPath = QString::fromLocal8Bit(argv[i + 3]);
                i += 3;
                QSize parsed;
                if (i + 1 < argc && parseSize(QString::fromLocal8Bit(argv[i + 1]), &parsed)) {
                    shotSize = parsed;
                    ++i;
                }
            }
        } else if (argument == QLatin1String("--image-shot")) {
            // Ventana real: la captura debe usar la misma fuente que el usuario.
            if (i + 3 < argc) {
                imageShotImage = QString::fromLocal8Bit(argv[i + 1]);
                imageShotBlock = QString::fromLocal8Bit(argv[i + 2]).toInt();
                imageShotPath = QString::fromLocal8Bit(argv[i + 3]);
                i += 3;
                QSize parsed;
                if (i + 1 < argc && parseSize(QString::fromLocal8Bit(argv[i + 1]), &parsed)) {
                    imageShotSize = parsed;
                    ++i;
                }
            }
        } else if (argument == QLatin1String("--read-shot")) {
            if (i + 3 < argc) {
                readShotImage = QString::fromLocal8Bit(argv[i + 1]);
                readShotBlock = QString::fromLocal8Bit(argv[i + 2]).toInt();
                readShotPath = QString::fromLocal8Bit(argv[i + 3]);
                i += 3;
                QSize parsed;
                if (i + 1 < argc && parseSize(QString::fromLocal8Bit(argv[i + 1]), &parsed)) {
                    readShotSize = parsed;
                    ++i;
                }
            }
        } else if (argument == QLatin1String("--download-fonts")) {
            headless = true;
            downloadFonts = true;
        } else if (argument == QLatin1String("--text-audit")) {
            headless = true;
            if (i + 1 < argc) {
                textAuditDir = QString::fromLocal8Bit(argv[i + 1]);
                ++i;
            }
        } else if (argument == QLatin1String("--settings-check")) {
            headless = true;
            if (i + 1 < argc) {
                settingsCheckImage = QString::fromLocal8Bit(argv[i + 1]);
                ++i;
            }
        } else if (argument == QLatin1String("--app-fonts")) {
            // Sin plataforma offscreen: su base de fuentes no es la de Windows
            // y dejaría fuera las fuentes instaladas. La ventana no se muestra.
            if (i + 3 < argc) {
                appFontsImage = QString::fromLocal8Bit(argv[i + 1]);
                appFontsBlock = QString::fromLocal8Bit(argv[i + 2]).toInt();
                appFontsPath = QString::fromLocal8Bit(argv[i + 3]);
                i += 3;
            }
        } else if (argument == QLatin1String("--settings-shot")) {
            if (i + 1 < argc) {
                settingsShotPath = QString::fromLocal8Bit(argv[i + 1]);
                ++i;
                if (i + 1 < argc && !QString::fromLocal8Bit(argv[i + 1]).startsWith(QLatin1String("--"))) {
                    settingsShotTab = QString::fromLocal8Bit(argv[i + 1]).toInt();
                    ++i;
                }
            }
        } else if (argument == QLatin1String("--font-provider-check")) {
            if (i + 1 < argc) {
                fontProviderCheckDir = QString::fromLocal8Bit(argv[i + 1]);
                ++i;
            }
        } else if (argument == QLatin1String("--window-shot")) {
            // Ventana real: la captura debe usar la misma fuente que el usuario.
            if (i + 1 < argc) {
                windowShotPath = QString::fromLocal8Bit(argv[i + 1]);
                ++i;
                QSize parsed;
                if (i + 1 < argc && parseSize(QString::fromLocal8Bit(argv[i + 1]), &parsed)) {
                    windowShotSize = parsed;
                    ++i;
                }
            }
        } else if (argument == QLatin1String("--drop-check")) {
            headless = true;
            if (i + 1 < argc) {
                dropCheckPath = QString::fromLocal8Bit(argv[i + 1]);
                ++i;
            }
        } else if (argument == QLatin1String("--ui-blocks")) {
            headless = true;
            if (i + 2 < argc) {
                uiBlocksImage = QString::fromLocal8Bit(argv[i + 1]);
                uiBlocksPath = QString::fromLocal8Bit(argv[i + 2]);
                i += 2;
                if (i + 1 < argc && !QString::fromLocal8Bit(argv[i + 1]).startsWith(QLatin1String("--"))) {
                    const QString candidate = QString::fromLocal8Bit(argv[i + 1]);
                    const int index = candidate.toInt();
                    if (candidate.endsWith(QLatin1String(".png"), Qt::CaseInsensitive))
                        uiBlocksShot = candidate;
                    else if (!candidate.isEmpty() && index != 0)
                        uiBlocksSplit = index - 1;
                    ++i;
                }
            }
        } else if (argument == QLatin1String("--bench-ocr")) {
            headless = true;
            while (i + 1 < argc) {
                const QString candidate = QString::fromLocal8Bit(argv[i + 1]);
                if (candidate.startsWith(QLatin1String("--")))
                    break;
                benchPaths.append(candidate);
                ++i;
            }
        } else if (argument == QLatin1String("--font-bench")) {
            headless = true;
            while (i + 1 < argc) {
                const QString candidate = QString::fromLocal8Bit(argv[i + 1]);
                if (candidate.startsWith(QLatin1String("--")))
                    break;
                fontBenchPaths.append(candidate);
                ++i;
            }
        }
    }
    // El bench de tipografías necesita el motor de fuentes nativo: con el
    // plugin offscreen el registro solo expone ~1324 familias y pierde las del
    // usuario (Lucida entre ellas), así que puntuaba peor que --font-match.
    if (headless && fontBenchPaths.isEmpty())
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QCoreApplication::setApplicationName(QStringLiteral("Koma"));
    QCoreApplication::setOrganizationName(QStringLiteral("Koma"));
    migrateSettings();
    QCoreApplication::setApplicationVersion(QStringLiteral("0.3.1"));

    QApplication application(argc, argv);
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/app-icon.ico")));

    // Idioma de la interfaz: English por defecto, español si se elige.
    // Debe instalarse después de QApplication, antes de crear la ventana.
    QSettings uiSettings;
    const QString uiLang = uiSettings.value(QStringLiteral("ui/language"), QStringLiteral("en")).toString();
    const QString translationsDir =
        QCoreApplication::applicationDirPath() + QStringLiteral("/translations");

    // Comprobación de traducciones desde la línea de comandos, sin tocar los
    // ajustes: --translation-check es|en.
    QString translationCheckLang;
    for (int index = 1; index < argc; ++index) {
        if (QString::fromLocal8Bit(argv[index]) != QLatin1String("--translation-check"))
            continue;
        translationCheckLang = QStringLiteral("es");
        if (index + 1 < argc) {
            const QString next = QString::fromLocal8Bit(argv[index + 1]);
            if (!next.startsWith(QLatin1String("--")))
                translationCheckLang = next;
        }
    }
    if (!translationCheckLang.isEmpty())
        return runTranslationCheck(translationCheckLang);

    QTranslator uiTranslator;
    QTranslator qtTranslator;
    {
        // Textos propios y textos de Qt (botones Abrir/Cancelar/Sí/No,
        // filtros de archivo). Sin el segundo, los diálogos nativos quedan en
        // inglés aunque la interfaz esté en español.
        const QString code = (uiLang == QStringLiteral("es")) ? QStringLiteral("es")
                                                               : QStringLiteral("en");
        const bool qtLoaded =
            qtTranslator.load(translationsDir + QStringLiteral("/qtbase_") + code + QStringLiteral(".qm"));
        const bool appLoaded = uiTranslator.load(
            translationsDir + QStringLiteral("/editor-trad_") + code + QStringLiteral(".qm"));
        // La última instalada se consulta primero: Qt base, luego la app.
        if (qtLoaded)
            QCoreApplication::installTranslator(&qtTranslator);
        if (appLoaded)
            QCoreApplication::installTranslator(&uiTranslator);
    }

    // Un tamaño de letra legible en toda la app (ventana y diálogos) y el
    // mismo look para los avisos y Ajustes, que antes salían sin estilo.
    // La fuente de la interfaz se mantiene fija: el tamaño configurable se
    // aplica solo a los textos del panel de detalles (transcripción/traducción).
#ifdef Q_OS_WIN
    QFont appFont(QStringLiteral("Segoe UI"));
    appFont.setPointSize(10);
#else
    QFont appFont = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    if (appFont.pointSize() <= 0 || appFont.pointSize() < 10)
        appFont.setPointSize(10);
#endif
    application.setFont(appFont);
    application.setStyle(QStringLiteral("Fusion"));
    application.setStyleSheet(komaAppStyleSheet(QSettings().value(QStringLiteral("ui/style"),
                                                                  QStringLiteral("light")).toString()));

    const QStringList arguments = QCoreApplication::arguments();
    if (arguments.contains(QStringLiteral("--check-plugins")))
        return checkPlugins();
    if (arguments.contains(QStringLiteral("--ui-actions-check")))
        return runUiActionsCheck();
    if (!fontCrossPath.isEmpty())
        return runFontCross(fontCrossPath, fontCrossCrop, fontCrossLanguage, fontCrossText,
                            fontCrossVertical);
    if (!fontPath.isEmpty())
        return runFontMatch(fontPath, fontCrop, fontText);
    if (!fontBenchPaths.isEmpty())
        return runFontBench(fontBenchPaths, ocrLanguage);
    if (!benchPaths.isEmpty())
        return runBench(benchPaths, ocrLanguage);
    if (!windowShotPath.isEmpty())
        return shootWindow(windowShotPath, windowShotSize);
    if (!dropCheckPath.isEmpty())
        return checkDrop(dropCheckPath);
    if (!uiBlocksPath.isEmpty())
        return runUiBlocks(uiBlocksImage, uiBlocksPath, uiBlocksShot, uiBlocksSplit);
    if (downloadFonts)
        return runDownloadFonts();
    if (!textAuditDir.isEmpty())
        return runTextAudit(textAuditDir);
    if (!settingsCheckImage.isEmpty())
        return runSettingsCheck(settingsCheckImage);
    if (!readShotPath.isEmpty())
        return shootReadWindow(readShotImage, readShotBlock, readShotPath, readShotSize);
    if (!imageShotPath.isEmpty())
        return shootImageWindow(imageShotImage, imageShotBlock, imageShotPath, imageShotSize);
    if (!shotPath.isEmpty())
        return shootFontList(shotImage, shotBlock, shotPath, shotSize);
    if (!appFontsPath.isEmpty())
        return dumpAppFonts(appFontsImage, appFontsBlock, appFontsPath);
    if (!fontProviderCheckDir.isEmpty())
        return runFontProviderCheck(fontProviderCheckDir);
    if (!settingsShotPath.isEmpty())
        return shootSettings(settingsShotPath, settingsShotTab);
    if (!uiCheckPath.isEmpty())
        return checkCancelUi(uiCheckPath);
    if (!ocrScorePath.isEmpty())
        return runOcrScore(ocrScorePath, ocrLanguage);
    if (headless)
        return runOcr(ocrPath, ocrLanguage, ocrAlternatives);

    MainWindow window;
    if (arguments.size() > 1)
        window.openPath(arguments.at(1));
    window.show();
    return application.exec();
}
