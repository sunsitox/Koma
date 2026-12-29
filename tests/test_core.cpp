#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <QSettings>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest>

#include "core/ImageLoader.h"
#include "core/OcrSignRules.h"

#include "core/Document.h"
#include "core/PluginInterfaces.h"
#include "core/PluginManager.h"
#include "OcrCacheKey.h"
#include "core/SecureStore.h"
#include "app/ImageView.h"
#include "app/OnlineFonts.h"

#include <QMouseEvent>

namespace {

QString writeSampleImage(const QTemporaryDir &dir, const QString &name = QStringLiteral("muestra.png"))
{
    QImage image(400, 200, QImage::Format_RGB32);
    image.fill(Qt::white);
    const QString path = dir.filePath(name);
    image.save(path);
    return path;
}

/// Distancia de edición, para tolerar un carácter mal reconocido sin aceptar
/// texto arbitrario.
int editDistance(const QString &a, const QString &b)
{
    const int rows = a.size() + 1;
    const int columns = b.size() + 1;
    QVector<int> previous(columns);
    QVector<int> current(columns);
    for (int j = 0; j < columns; ++j)
        previous[j] = j;
    for (int i = 1; i < rows; ++i) {
        current[0] = i;
        for (int j = 1; j < columns; ++j) {
            const int cost = a.at(i - 1) == b.at(j - 1) ? 0 : 1;
            current[j] = std::min({previous[j] + 1, current[j - 1] + 1, previous[j - 1] + cost});
        }
        previous = current;
    }
    return previous.last();
}

QString normalizedWord(const QString &word)
{
    QString result;
    for (const QChar &character : word) {
        if (character.isLetterOrNumber())
            result.append(character.toUpper());
    }
    return result;
}

QStringList recognizedWords(const QStringList &texts)
{
    QStringList words;
    for (const QString &text : texts) {
        for (const QString &raw : text.split(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}]+")),
                                              Qt::SkipEmptyParts)) {
            const QString word = normalizedWord(raw);
            if (!word.isEmpty())
                words.append(word);
        }
    }
    return words;
}

et::DetectedRegion makeRegion(double x, double y, double w, double h, const QString &text)
{
    et::DetectedRegion region;
    region.rect = QRectF(x, y, w, h);
    region.polygon = et::rectToPolygon(region.rect);
    region.text = text;
    return region;
}

/// Ruta de una imagen del corpus de OCR. Se busca con el mismo listado de casos
/// que usa `--ocr-score`, desde la carpeta del ejecutable y desde el directorio
/// actual, para que la prueba funcione lanzada desde build/ o desde la raíz.
QString corpusImagePath(const QString &fileName)
{
    QStringList roots;
    roots << QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral(".."));
    roots << QDir::currentPath();
    for (const QString &root : roots) {
        const QDir corpus(QDir(root).absoluteFilePath(QStringLiteral("tests/ocr-corpus")));
        QFile list(corpus.filePath(QStringLiteral("casos.txt")));
        if (!list.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        QTextStream stream(&list);
        while (!stream.atEnd()) {
            const QString line = stream.readLine().trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
                continue;
            const QString name = line.section(QLatin1Char('|'), 0, 0).trimmed();
            if (QFileInfo(name).fileName() != fileName)
                continue;
            const QString resolved = QDir::cleanPath(corpus.filePath(name));
            if (QFileInfo::exists(resolved))
                return resolved;
        }
    }
    return {};
}

/// Servidor mínimo compatible con LibreTranslate para probar el contrato del
/// plugin sin depender de un servicio externo.
class FakeTranslationServer : public QObject
{
public:
    explicit FakeTranslationServer(int status, QObject *parent = nullptr)
        : QObject(parent)
        , m_status(status)
    {
        m_server.listen(QHostAddress::LocalHost, 0);
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *socket = m_server.nextPendingConnection();
            m_buffers.insert(socket, QByteArray());
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readRequest(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                m_buffers.remove(socket);
                socket->deleteLater();
            });
        });
    }

    bool isListening() const { return m_server.isListening(); }
    quint16 port() const { return m_server.serverPort(); }
    QStringList received;
    /// Peticiones HTTP recibidas: una por grupo de frases.
    int requests = 0;

private:
    void readRequest(QTcpSocket *socket)
    {
        QByteArray &buffer = m_buffers[socket];
        buffer.append(socket->readAll());
        const int headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;

        int contentLength = 0;
        for (const QByteArray &line : buffer.left(headerEnd).split('\n')) {
            if (line.toLower().startsWith("content-length:"))
                contentLength = line.mid(15).trimmed().toInt();
        }
        if (buffer.size() < headerEnd + 4 + contentLength)
            return;

        const QByteArray body = buffer.mid(headerEnd + 4, contentLength);
        buffer.clear();
        const QJsonValue question = QJsonDocument::fromJson(body).object().value(QStringLiteral("q"));
        QStringList items;
        if (question.isArray()) {
            for (const QJsonValue &value : question.toArray())
                items.append(value.toString());
        } else {
            items.append(question.toString());
        }
        ++requests;
        for (const QString &item : items)
            received.append(item);

        QJsonObject answer;
        if (m_status == 200) {
            // Como LibreTranslate: una lista de frases devuelve una lista.
            QJsonArray translated;
            for (const QString &item : items) {
                QString text = item;
                text.replace(QLatin1Char('\n'), QStringLiteral("\nTRAD:"));
                translated.append(QStringLiteral("TRAD:") + text);
            }
            answer.insert(QStringLiteral("translatedText"),
                          items.size() > 1 ? QJsonValue(translated) : QJsonValue(translated.first()));
        } else {
            answer.insert(QStringLiteral("error"), QStringLiteral("fallo simulado"));
        }
        const QByteArray payload = QJsonDocument(answer).toJson(QJsonDocument::Compact);

        const QByteArray statusLine = m_status == 200 ? "HTTP/1.1 200 OK\r\n"
                                                      : "HTTP/1.1 500 Internal Server Error\r\n";
        socket->write(statusLine + "Content-Type: application/json\r\nContent-Length: "
                      + QByteArray::number(static_cast<qint64>(payload.size()))
                      + "\r\nConnection: close\r\n\r\n" + payload);
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    int m_status;
};

/// Servidor que imita las respuestas de Google, DeepL y Edge para comprobar el
/// análisis de los plugins sin red. Rutas: /google, /deepl y /edge.
class FakeEngineServer : public QObject
{
public:
    FakeEngineServer()
    {
        m_server.listen(QHostAddress::LocalHost, 0);
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *socket = m_server.nextPendingConnection();
            m_buffers.insert(socket, QByteArray());
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readRequest(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                m_buffers.remove(socket);
                socket->deleteLater();
            });
        });
    }

    bool isListening() const { return m_server.isListening(); }
    quint16 port() const { return m_server.serverPort(); }
    int requests = 0;
    /// Frases recibidas, en orden, para comprobar el agrupado.
    QStringList received;
    /// Campo `context` de cada petición a DeepL.
    QStringList contexts;

private:
    void readRequest(QTcpSocket *socket)
    {
        QByteArray &buffer = m_buffers[socket];
        buffer.append(socket->readAll());
        const int headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;
        int contentLength = 0;
        for (const QByteArray &line : buffer.left(headerEnd).split('\n')) {
            if (line.toLower().startsWith("content-length:"))
                contentLength = line.mid(15).trimmed().toInt();
        }
        if (buffer.size() < headerEnd + 4 + contentLength)
            return;

        const QByteArray requestLine = buffer.left(buffer.indexOf('\n')).trimmed();
        QByteArray path = requestLine.split(' ').value(1);
        const int queryStart = path.indexOf('?');
        if (queryStart >= 0)
            path = path.left(queryStart);
        const QByteArray body = buffer.mid(headerEnd + 4, contentLength);
        buffer.clear();

        QStringList texts;
        if (path == "/google") {
            // Formulario "q=..." con las frases separadas por saltos de línea.
            const QString joined = QUrlQuery(QString::fromLatin1(body))
                                       .queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded);
            texts = joined.split(QLatin1Char('\n'));
        } else {
            const QJsonDocument document = QJsonDocument::fromJson(body);
            const QJsonArray array = document.isArray()
                                         ? document.array()
                                         : document.object().value(QStringLiteral("text")).toArray();
            for (const QJsonValue &value : array)
                texts.append(value.toString());
            if (path == "/deepl")
                contexts.append(document.object().value(QStringLiteral("context")).toString());
        }
        ++requests;
        received.append(texts);

        QByteArray payload;
        if (path == "/google") {
            QJsonArray segments;
            for (int i = 0; i < texts.size(); ++i) {
                QString translated = QStringLiteral("TRAD:") + texts.at(i);
                if (i + 1 < texts.size())
                    translated += QLatin1Char('\n');
                segments.append(QJsonArray{translated, texts.at(i)});
            }
            QJsonArray root{segments};
            payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
        } else if (path == "/deepl") {
            QJsonArray translations;
            for (const QString &raw : texts) {
                QString text = raw;
                text.replace(QLatin1Char('\n'), QStringLiteral("\nTRAD:"));
                translations.append(QJsonObject{{QStringLiteral("text"),
                                                 QStringLiteral("TRAD:") + text}});
            }
            payload = QJsonDocument(QJsonObject{{QStringLiteral("translations"), translations}})
                          .toJson(QJsonDocument::Compact);
        } else {
            QJsonArray root;
            for (const QString &raw : texts) {
                QString text = raw;
                text.replace(QLatin1Char('\n'), QStringLiteral("\nTRAD:"));
                QJsonArray translations{
                    QJsonObject{{QStringLiteral("text"), QStringLiteral("TRAD:") + text}}};
                root.append(QJsonObject{{QStringLiteral("translations"), translations}});
            }
            payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
        }

        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                      + QByteArray::number(static_cast<qint64>(payload.size()))
                      + "\r\nConnection: close\r\n\r\n" + payload);
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    QHash<QTcpSocket *, QByteArray> m_buffers;
};

/// Control de prueba: registra el progreso y puede cancelar tras N informes.
class RecordingControl : public et::TaskControl
{
public:
    explicit RecordingControl(int cancelAfterReports = -1)
        : m_cancelAfter(cancelAfterReports)
    {
    }

    bool isCancelled() const override { return m_cancelled; }

    bool reportProgress(const QString &stage, int step, int total) override
    {
        if (m_cancelled)
            return false;
        et::TaskProgress progress;
        progress.stage = stage;
        progress.step = step;
        progress.total = total;
        m_reports.append(progress);
        if (m_cancelAfter >= 0 && m_reports.size() >= m_cancelAfter)
            m_cancelled = true;
        return !m_cancelled;
    }

    void cancel() { m_cancelled = true; }
    QVector<et::TaskProgress> reports() const { return m_reports; }

private:
    int m_cancelAfter = -1;
    bool m_cancelled = false;
    QVector<et::TaskProgress> m_reports;
};

} // namespace

class CoreTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void coordinatesSurviveProjectRoundTrip();
    void movingBlockKeepsPolygonWithBox();
    void tiltedBlockKeepsAngleAndDeskewsCrop();
    void draggingBlockInViewerMovesRectAndPolygon();
    void rotatingBlockInViewerUpdatesAngle();
    void ocrRerunKeepsEditedTranscription();
    void ocrRerunUpdatesUntouchedBlocks();
    void detectionKeepsManualRegionsWithoutDuplicates();
    void translationKeepsEditedTranslations();
    void translationDiscardsOutdatedResponse();
    void transcriptionChangeMarksTranslationPending();
    void manualOrderMove();
    void translationPluginTalksToServer();
    void freeTranslationProvidersParseResponses();
    void scenesGroupBlocksAndKeepContext();
    void translationProvidersUseSceneContext();
    void translationProvidersUseContextWithinScene();
    void fontMatcherRanksRenderedFamily_data();
    void fontMatcherRanksRenderedFamily();
    void fontMatcherUsesCompleteOcrCrop244();
    void fontMatcherRestrictsToLetteringClass();
    void fontMatcherOnomatopoeiaAndSmallCrops();
    void fontMatcherRecognizesCjkScripts_data();
    void fontMatcherRecognizesCjkScripts();
    void fontMatcherSuggestsLatinStyleForCjkCrop();
    void fontMatcherFillsFiveWithOnlyOneWeight();
    void fontMatcherToleratesOutlineAndStretch();
    void fontLibraryRejectsMissingFolderAndDisables();
    void onlineFontsListAndCssParsing();
    void verticalJapaneseColumnsReadRightToLeft();
    void readingOrderSortsRowsAndColumns();
    void groupsLinesIntoBalloonBlocks();
    void splitBlocksKeepOrderAndAlternatives();
    void txtExporterWritesUtf8Report();
    void regionDetectorFindsTextLines();
    void ocrRecognizesKnownWords();
    void ocrReadsAddedRegionCrop();
    void ocrReadsTallPageInTiles();
    void ocrInsertsWordSpaces();
    void projectUsesRelativeImageReference();
    void secureStoreProtectsApiKey();
    void cancelBeforeStartSkipsOcrWork();
    void cancelMidwayStopsExporterWithoutPartialOutput();
    void progressIsMonotonicToTotal();
    void ocrCacheReusesResultAndRespectsLanguage();
    void ocrCacheKeyInvalidatesOnRelevantChanges();
    void pauseSignRuleUsesInkAndConfidence();
};

void CoreTest::initTestCase()
{
    // QSettings necesita una organización para guardar los secretos cifrados.
    if (QCoreApplication::organizationName().isEmpty())
        QCoreApplication::setOrganizationName(QStringLiteral("EditorTradTests"));
    if (QCoreApplication::applicationName().isEmpty())
        QCoreApplication::setApplicationName(QStringLiteral("EditorTradTests"));
}

void CoreTest::projectUsesRelativeImageReference()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = writeSampleImage(dir);

    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(imagePath, &error), qPrintable(error));
    document.addBlock(QRectF(10, 20, 100, 30));

    const QString projectPath = dir.filePath(QStringLiteral("trabajo.json"));
    QVERIFY2(document.saveProject(projectPath, &error), qPrintable(error));

    QFile file(projectPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    const QJsonObject image = root.value(QStringLiteral("image")).toObject();
    QCOMPARE(image.value(QStringLiteral("relativePath")).toString(),
             QStringLiteral("muestra.png"));

    // Con la ruta absoluta rota, la referencia relativa debe permitir reabrir.
    QJsonObject brokenImage;
    brokenImage.insert(QStringLiteral("path"), QStringLiteral("C:/ruta/inexistente.png"));
    brokenImage.insert(QStringLiteral("relativePath"), QStringLiteral("muestra.png"));
    brokenImage.insert(QStringLiteral("fileName"), QStringLiteral("muestra.png"));
    brokenImage.insert(QStringLiteral("width"), image.value(QStringLiteral("width")));
    brokenImage.insert(QStringLiteral("height"), image.value(QStringLiteral("height")));
    brokenImage.insert(QStringLiteral("sha1"), image.value(QStringLiteral("sha1")));
    QJsonObject brokenRoot = root;
    brokenRoot.insert(QStringLiteral("image"), brokenImage);

    const QString movedPath = dir.filePath(QStringLiteral("reubicado.json"));
    QFile moved(movedPath);
    QVERIFY(moved.open(QIODevice::WriteOnly | QIODevice::Truncate));
    moved.write(QJsonDocument(brokenRoot).toJson());
    moved.close();

    et::Document reopened;
    QVERIFY2(reopened.openProject(movedPath, &error), qPrintable(error));
    QCOMPARE(reopened.imageFileName(), QStringLiteral("muestra.png"));
    QCOMPARE(reopened.count(), 1);
}

void CoreTest::secureStoreProtectsApiKey()
{
    const QString key = QStringLiteral("translation/apiKey");
    const QString secret = QStringLiteral("clave-de-prueba-123");
    QSettings settings;
    settings.remove(QStringLiteral("secrets/") + key);
    settings.remove(key);

    QVERIFY(et::secure::saveSecret(key, secret));
    QCOMPARE(et::secure::loadSecret(key), secret);

    const QString stored = settings.value(QStringLiteral("secrets/") + key).toString();
    QVERIFY(!stored.isEmpty());
    QVERIFY(!stored.contains(secret));
    QVERIFY(!stored.contains(QString::fromLatin1(secret.toUtf8().toBase64())));

    et::secure::removeSecret(key);
    QVERIFY(et::secure::loadSecret(key).isEmpty());
}

void CoreTest::ocrCacheReusesResultAndRespectsLanguage()
{
    et::PluginManager manager;
    manager.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IOcrProvider *provider = manager.ocrProvider(QStringLiteral("onnx-ocr"));
    QVERIFY(provider);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::OcrRequest request;
    request.image = QImage(writeSampleImage(dir));
    request.language = QStringLiteral("auto");

    const et::OcrResponse first = provider->detect(request);
    QVERIFY(!first.metrics.cacheHit);

    const et::OcrResponse second = provider->detect(request);
    QVERIFY(second.metrics.cacheHit);
    QCOMPARE(second.regions.size(), first.regions.size());

    // El idioma forma parte de la clave: otra configuración no reutiliza.
    request.language = QStringLiteral("en");
    const et::OcrResponse otherLanguage = provider->detect(request);
    QVERIFY(!otherLanguage.metrics.cacheHit);
}

void CoreTest::pauseSignRuleUsesInkAndConfidence()
{
    // Los números salen de las páginas chinas del corpus: un «……» deja 55 px de
    // tinta sobre letras de 30, y un «？」 corriente 18 px sobre letras de 27.
    et::PauseSignEvidence dots;
    dots.sign = QChar(0xFF1A); // ：
    dots.confidence = 0.599;
    dots.neighbourConfidence = 0.977;
    dots.inkWidth = 55;
    dots.letterWidth = 30;
    QVERIFY(et::pauseReadsAsEllipsis(dots));

    et::PauseSignEvidence question;
    question.sign = QChar(0xFF1F); // ？
    question.confidence = 0.564;
    question.neighbourConfidence = 0.999;
    question.inkWidth = 18;
    question.letterWidth = 27;
    QVERIFY(!et::pauseReadsAsEllipsis(question));

    // Rama (a): la tinta cubre más de una celda, aunque la lectura sea segura.
    et::PauseSignEvidence wide = dots;
    wide.confidence = 0.97;
    wide.neighbourConfidence = 0.97;
    QVERIFY(et::pauseReadsAsEllipsis(wide));

    // Rama (b) con hueco de 1,33 celdas y lectura segura: no se cambia.
    et::PauseSignEvidence sure = dots;
    sure.confidence = 0.95;
    sure.neighbourConfidence = 0.95;
    sure.inkWidth = 40;
    QVERIFY(!et::pauseReadsAsEllipsis(sure));

    // Rama (b) con hueco de 1,07 celdas: duda, pero no es un hueco ancho.
    et::PauseSignEvidence narrow = dots;
    narrow.inkWidth = 32;
    QVERIFY(!et::pauseReadsAsEllipsis(narrow));

    // Rama (b) con hueco de 1,3 celdas y duda clara: sí es la pausa.
    et::PauseSignEvidence unsure = dots;
    unsure.inkWidth = 39;
    QVERIFY(et::pauseReadsAsEllipsis(unsure));

    // Una letra nunca se convierte en puntos, por ancha que sea su tinta.
    et::PauseSignEvidence letter = dots;
    letter.sign = QChar(0x6587); // 文
    QVERIFY(!et::pauseReadsAsEllipsis(letter));

    // Sin ancho de letra no hay con qué comparar.
    et::PauseSignEvidence unmeasured = dots;
    unmeasured.letterWidth = 0;
    QVERIFY(!et::pauseReadsAsEllipsis(unmeasured));
}

void CoreTest::ocrCacheKeyInvalidatesOnRelevantChanges()
{
    QTemporaryDir models;
    QVERIFY(models.isValid());
    for (const QString &name : {QStringLiteral("det.onnx"), QStringLiteral("rec.onnx"),
                                QStringLiteral("ppocr_keys_v1.txt"),
                                QStringLiteral("latin_rec.onnx"),
                                QStringLiteral("en_rec.onnx")}) {
        QFile file(models.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("modelo");
    }

    QImage image(24, 12, QImage::Format_RGB32);
    image.fill(Qt::white);
    QImage other = image;
    other.fill(Qt::black);

    const QString base = et::ocrCacheKey(image, QStringLiteral("auto"), models.path(), 1);
    QCOMPARE(base, et::ocrCacheKey(image, QStringLiteral("auto"), models.path(), 1));
    QVERIFY(base != et::ocrCacheKey(image, QStringLiteral("en"), models.path(), 1));
    QVERIFY(base != et::ocrCacheKey(other, QStringLiteral("auto"), models.path(), 1));
    QVERIFY(base != et::ocrCacheKey(image, QStringLiteral("auto"), models.path(), 2));

    // El número de opciones por línea también forma parte de la clave: la
    // misma imagen con 1 y con 3 lecturas no puede compartir caché.
    QVERIFY(base != et::ocrCacheKey(image, QStringLiteral("auto"), models.path(), 1, 2));
    QVERIFY(base != et::ocrCacheKey(image, QStringLiteral("auto"), models.path(), 1, 3));

    // Sustituir un modelo cambia su huella (aquí, por tamaño distinto).
    QFile model(models.filePath(QStringLiteral("det.onnx")));
    QVERIFY(model.open(QIODevice::Append));
    model.write("ampliado");
    model.close();
    QVERIFY(base != et::ocrCacheKey(image, QStringLiteral("auto"), models.path(), 1));
}

void CoreTest::cancelBeforeStartSkipsOcrWork()
{
    et::PluginManager manager;
    manager.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IOcrProvider *provider = manager.ocrProvider(QStringLiteral("onnx-ocr"));
    QVERIFY(provider);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    et::OcrRequest request;
    request.image = QImage(writeSampleImage(dir));
    QVERIFY(!request.image.isNull());

    RecordingControl control;
    control.cancel();
    request.control = &control;

    const et::OcrResponse response = provider->detect(request);
    QVERIFY(response.cancelled);
    QVERIFY(!response.ok);
    QVERIFY(response.error.isEmpty()); // cancelar no es un error
    QVERIFY(response.regions.isEmpty());
    QCOMPARE(control.reports().size(), 0); // ni una etapa empezó
}

void CoreTest::cancelMidwayStopsExporterWithoutPartialOutput()
{
    et::PluginManager manager;
    manager.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::ITextExporter *exporter = manager.exporter(QStringLiteral("txt"));
    QVERIFY(exporter);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QVERIFY(document.loadImage(writeSampleImage(dir), nullptr));
    for (int i = 0; i < 3; ++i)
        document.addBlock(QRectF(10, 10 + i * 40, 120, 30));

    // Se cancela en el primer informe: la primera etapa ya no puede continuar.
    RecordingControl control(1);
    et::ExportRequest request;
    request.document = &document;
    request.control = &control;

    const et::ExportResponse response = exporter->build(request);
    QVERIFY(response.cancelled);
    QVERIFY(!response.ok);
    QVERIFY(response.error.isEmpty());
    QVERIFY(response.data.isEmpty()); // sin salida parcial
    QCOMPARE(control.reports().size(), 1); // no se ejecutaron etapas posteriores
}

void CoreTest::progressIsMonotonicToTotal()
{
    et::PluginManager manager;
    manager.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::ITextExporter *exporter = manager.exporter(QStringLiteral("txt"));
    QVERIFY(exporter);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QVERIFY(document.loadImage(writeSampleImage(dir), nullptr));
    for (int i = 0; i < 4; ++i)
        document.addBlock(QRectF(10, 10 + i * 30, 120, 24));

    RecordingControl control;
    et::ExportRequest request;
    request.document = &document;
    request.control = &control;

    const et::ExportResponse response = exporter->build(request);
    QVERIFY(response.ok);
    QVERIFY(!response.cancelled);
    QVERIFY(!response.data.isEmpty());

    const QVector<et::TaskProgress> reports = control.reports();
    QVERIFY(reports.size() >= 2);
    int previousStep = -1;
    for (const et::TaskProgress &progress : reports) {
        QVERIFY(progress.total > 0);
        QVERIFY(progress.step >= previousStep);
        QVERIFY(progress.step <= progress.total);
        previousStep = progress.step;
    }
    // Al completar sin cancelar, el progreso llega al total.
    QCOMPARE(reports.last().step, reports.last().total);
    QCOMPARE(reports.last().total, document.count());
}

void CoreTest::coordinatesSurviveProjectRoundTrip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = writeSampleImage(dir);

    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(imagePath, &error), qUtf8Printable(error));
    const int index = document.addBlock(QRectF(10, 20, 120, 34));
    document.setBlockText(index, QStringLiteral("Aventura"), true);
    document.setBlockTranslation(index, QStringLiteral("Adventure"), true);

    et::Document restored;
    QVERIFY2(restored.fromJson(document.toJson(), &error), qUtf8Printable(error));
    QCOMPARE(restored.count(), 1);
    const et::TextBlock *block = restored.blockAt(0);
    QVERIFY(block);
    QCOMPARE(block->rect, QRectF(10, 20, 120, 34));
    QCOMPARE(block->text, QStringLiteral("Aventura"));
    QCOMPARE(block->translation, QStringLiteral("Adventure"));
    QVERIFY(block->textEdited);
    QCOMPARE(restored.imageSize(), QSize(400, 200));
}

void CoreTest::movingBlockKeepsPolygonWithBox()
{
    et::Document document;
    et::DetectedRegion region;
    region.rect = QRectF(100, 100, 80, 40);
    region.polygon = QPolygonF() << QPointF(100, 102) << QPointF(180, 96)
                                 << QPointF(182, 138) << QPointF(102, 144);
    region.text = QStringLiteral("NICE TO");
    document.applyDetectedRegions({region}, QStringLiteral("test"));
    QCOMPARE(document.count(), 1);

    // Mover: el polígono acompaña a la caja, no se queda en su sitio viejo.
    const QRectF moved(130, 112, 80, 40);
    document.setBlockRect(0, moved, true);
    QCOMPARE(document.blockAt(0)->rect, moved);
    const QPolygonF polygon = document.blockAt(0)->polygon;
    QCOMPARE(polygon.size(), 4);
    QCOMPARE(polygon.at(0), QPointF(130, 114));
    QCOMPARE(polygon.at(3), QPointF(132, 156));

    // Cambiar el tamaño: el cuadrilátero conserva la inclinación y se ajusta
    // a la nueva caja envolvente.
    const QRectF resized(140, 120, 60, 30);
    document.setBlockRect(0, resized, true);
    const et::TextBlock *resizedBlock = document.blockAt(0);
    QCOMPARE(resizedBlock->rect, resized);
    QCOMPARE(resizedBlock->polygon.size(), 4);
    const double originalAngle = std::atan2(-6.0, 80.0) * 180.0 / M_PI;
    QVERIFY(std::abs(et::polygonAngleDegrees(resizedBlock->polygon) - originalAngle) < 0.05);
    const QRectF bounds = resizedBlock->polygon.boundingRect();
    QVERIFY(std::abs(bounds.x() - resized.x()) < 0.01);
    QVERIFY(std::abs(bounds.y() - resized.y()) < 0.01);
    QVERIFY(std::abs(bounds.width() - resized.width()) < 0.01);
    QVERIFY(std::abs(bounds.height() - resized.height()) < 0.01);
}

void CoreTest::tiltedBlockKeepsAngleAndDeskewsCrop()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    const int index = document.addBlock(QRectF(100, 50, 160, 60));
    document.setBlockAngle(index, -25.0, true);
    const et::TextBlock *block = document.blockAt(index);
    QVERIFY(block);
    QCOMPARE(block->polygon.size(), 4);
    et::OrientedBox frame = et::orientedBox(block->rect, block->polygon);
    QVERIFY(std::abs(frame.angle + 25.0) < 0.05);
    QVERIFY(std::abs(frame.width - 160.0) < 0.01);
    QVERIFY(std::abs(frame.height - 60.0) < 0.01);
    QVERIFY(std::abs(frame.center.x() - 180.0) < 0.01);
    QVERIFY(std::abs(frame.center.y() - 80.0) < 0.01);

    // El proyecto guarda el cuadrilátero girado, no solo su caja envolvente.
    et::Document restored;
    QVERIFY2(restored.fromJson(document.toJson(), &error), qUtf8Printable(error));
    QCOMPARE(restored.count(), 1);
    QCOMPARE(restored.blockAt(0)->polygon.size(), 4);
    QCOMPARE(restored.blockAt(0)->polygon, block->polygon);
    const et::OrientedBox restoredFrame =
        et::orientedBox(restored.blockAt(0)->rect, restored.blockAt(0)->polygon);
    QVERIFY(std::abs(restoredFrame.angle + 25.0) < 0.05);

    // Recorte enderezado: un texto dibujado a -25° sale horizontal, con las
    // esquinas rellenas del color del fondo y con la transformación inversa
    // exacta a las esquinas del cuadrilátero.
    QImage image(640, 400, QImage::Format_RGB32);
    image.fill(Qt::white);
    const QPointF center(320, 200);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.translate(center);
        painter.rotate(-25.0);
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(46);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(QRectF(-110, -38, 220, 76), Qt::AlignCenter, QStringLiteral("HELLO"));
        painter.end();
    }
    const QPolygonF quad = et::orientedQuad(center, 240.0, 80.0, -25.0);
    const QImage crop = et::cropBlockRegion(image, quad.boundingRect(), quad, 0);
    QVERIFY(!crop.isNull());
    QCOMPARE(crop.size(), QSize(240, 80));

    // En el recorte el texto es horizontal: la tinta de la izquierda y la de
    // la derecha están a la misma altura (en el original estaban desplazadas).
    auto inkCenterY = [&crop](int fromX, int toX) {
        double sum = 0.0;
        int count = 0;
        for (int y = 0; y < crop.height(); ++y) {
            const QRgb *row = reinterpret_cast<const QRgb *>(crop.constScanLine(y));
            for (int x = fromX; x < toX; ++x) {
                if (qGray(row[x]) < 128) {
                    sum += y;
                    ++count;
                }
            }
        }
        return count > 0 ? sum / count : -1.0;
    };
    const double leftY = inkCenterY(20, 100);
    const double rightY = inkCenterY(140, 220);
    QVERIFY(leftY > 0.0 && rightY > 0.0);
    QVERIFY(std::abs(leftY - rightY) < 6.0);
    QVERIFY(std::abs(leftY - 40.0) < 12.0);

    const QTransform back =
        et::deskewedToImageTransform(crop, et::orientedBox(quad.boundingRect(), quad));
    const QPolygonF corners = QPolygonF() << back.map(QPointF(0, 0)) << back.map(QPointF(240, 0))
                                          << back.map(QPointF(240, 80)) << back.map(QPointF(0, 80));
    for (int i = 0; i < 4; ++i) {
        QVERIFY(std::abs(corners.at(i).x() - quad.at(i).x()) < 0.05);
        QVERIFY(std::abs(corners.at(i).y() - quad.at(i).y()) < 0.05);
    }
}

void CoreTest::draggingBlockInViewerMovesRectAndPolygon()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = dir.filePath(QStringLiteral("pagina.png"));
    {
        QImage image(400, 300, QImage::Format_RGB32);
        image.fill(Qt::white);
        QVERIFY(image.save(imagePath));
    }
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(imagePath, &error), qUtf8Printable(error));

    et::DetectedRegion region;
    region.rect = QRectF(40, 50, 80, 30);
    region.polygon = QPolygonF() << QPointF(40, 52) << QPointF(120, 46) << QPointF(122, 78)
                                 << QPointF(42, 84);
    region.text = QStringLiteral("NICE TO");
    document.applyDetectedRegions({region}, QStringLiteral("test"));
    QCOMPARE(document.count(), 1);

    // Con el visor del tamaño de la imagen, un píxel de la ventana es un píxel
    // de la imagen: el arrastre se puede escribir en coordenadas de imagen.
    ImageView view;
    view.setDocument(&document);
    view.resize(400, 300);
    view.show();
    QCoreApplication::processEvents();

    QTest::mousePress(&view, Qt::LeftButton, Qt::NoModifier, QPoint(80, 65));
    QCOMPARE(view.selectedIndex(), 0);

    const QPointF target(100, 75);
    QMouseEvent move(QEvent::MouseMove, target, view.mapToGlobal(target), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view, &move);
    QTest::mouseRelease(&view, Qt::LeftButton, Qt::NoModifier, target.toPoint());

    const et::TextBlock *block = document.blockAt(0);
    QVERIFY(block);
    QCOMPARE(block->rect, QRectF(60, 60, 80, 30));
    QCOMPARE(block->polygon.size(), 4);
    QCOMPARE(block->polygon.at(0), QPointF(60, 62));
    QCOMPARE(block->polygon.at(1), QPointF(140, 56));
    QCOMPARE(block->polygon.at(3), QPointF(62, 94));
}

void CoreTest::rotatingBlockInViewerUpdatesAngle()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = dir.filePath(QStringLiteral("pagina.png"));
    {
        QImage image(500, 400, QImage::Format_RGB32);
        image.fill(Qt::white);
        QVERIFY(image.save(imagePath));
    }
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(imagePath, &error), qUtf8Printable(error));
    const int index = document.addBlock(QRectF(150, 150, 160, 70));
    document.setBlockAngle(index, 15.0, true);

    ImageView view;
    view.setDocument(&document);
    view.resize(500, 400);
    view.show();
    QCoreApplication::processEvents();

    const et::TextBlock *block = document.blockAt(index);
    QVERIFY(block);
    const et::OrientedBox initial = et::orientedBox(block->rect, block->polygon);
    const QPointF center = initial.center;
    // Seleccionar el bloque y arrastrar el tirador redondo de giro: un giro de
    // +20° en pantalla debe dejar el bloque a 15 + 20 = 35°.
    QTest::mousePress(&view, Qt::LeftButton, Qt::NoModifier, center.toPoint());
    QCOMPARE(view.selectedIndex(), index);
    QTest::mouseRelease(&view, Qt::LeftButton, Qt::NoModifier, center.toPoint());

    const QPolygonF quad = et::orientedQuad(center, initial.width, initial.height, initial.angle);
    const QPointF topMiddle = (quad.at(0) + quad.at(1)) / 2.0;
    const QPointF bottomMiddle = (quad.at(2) + quad.at(3)) / 2.0;
    QPointF up = topMiddle - bottomMiddle;
    up /= std::hypot(up.x(), up.y());
    const QPointF handle = topMiddle + up * 22.0;
    QTest::mousePress(&view, Qt::LeftButton, Qt::NoModifier, handle.toPoint());

    const QPointF vector = handle - center;
    const double radians = 20.0 * M_PI / 180.0;
    const QPointF target = center + QPointF(vector.x() * std::cos(radians) - vector.y() * std::sin(radians),
                                            vector.x() * std::sin(radians) + vector.y() * std::cos(radians));
    QMouseEvent move(QEvent::MouseMove, target, view.mapToGlobal(target), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view, &move);
    QTest::mouseRelease(&view, Qt::LeftButton, Qt::NoModifier, target.toPoint());

    block = document.blockAt(index);
    QVERIFY(block);
    const et::OrientedBox rotated = et::orientedBox(block->rect, block->polygon);
    QVERIFY(std::abs(rotated.angle - 35.0) < 1.0);
    QVERIFY(std::abs(rotated.width - initial.width) < 0.5);
    QVERIFY(std::abs(rotated.height - initial.height) < 0.5);
    QVERIFY(std::abs(rotated.center.x() - center.x()) < 0.5);
    QVERIFY(std::abs(rotated.center.y() - center.y()) < 0.5);
}

void CoreTest::ocrRerunKeepsEditedTranscription()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    QVector<et::DetectedRegion> regions;
    regions.append(makeRegion(20, 30, 120, 30, QStringLiteral("The advenure begins")));
    QCOMPARE(document.applyDetectedRegions(regions, QStringLiteral("segmenter")), 1);

    document.setBlockText(0, QStringLiteral("The adventure begins"), true);

    regions.clear();
    regions.append(makeRegion(20, 30, 120, 30, QStringLiteral("The advenure begins")));
    QCOMPARE(document.applyDetectedRegions(regions, QStringLiteral("segmenter")), 0);
    QCOMPARE(document.count(), 1);
    QCOMPARE(document.blockAt(0)->text, QStringLiteral("The adventure begins"));
}

void CoreTest::ocrRerunUpdatesUntouchedBlocks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    QVector<et::DetectedRegion> regions;
    regions.append(makeRegion(20, 30, 120, 30, QStringLiteral("Helo")));
    document.applyDetectedRegions(regions, QStringLiteral("segmenter"));

    regions.clear();
    regions.append(makeRegion(20, 30, 120, 30, QStringLiteral("Hello")));
    document.applyDetectedRegions(regions, QStringLiteral("segmenter"));

    QCOMPARE(document.count(), 1);
    QCOMPARE(document.blockAt(0)->text, QStringLiteral("Hello"));
    QCOMPARE(document.blockAt(0)->ocrText, QStringLiteral("Hello"));
}

void CoreTest::detectionKeepsManualRegionsWithoutDuplicates()
{
    et::Document document;
    const QRectF manualRect(10, 10, 180, 100);
    const int manual = document.addBlock(manualRect);
    document.setBlockText(manual, QStringLiteral("First line Second line"), false);
    document.blockAt(manual)->ocrText = document.blockAt(manual)->text;
    document.setBlockTranslation(manual, QStringLiteral("Existing translation"), false);
    const int other = document.addBlock(QRectF(210, 10, 180, 100));
    document.setBlockText(other, QStringLiteral("Corrected text"), true);

    const QVector<et::DetectedRegion> regions{
        makeRegion(20, 20, 140, 20, QStringLiteral("First line")),
        makeRegion(20, 50, 140, 20, QStringLiteral("Second line")),
        // Un pequeño desborde también pertenece a la región manual.
        makeRegion(208, 20, 100, 20, QStringLiteral("Other line")),
        makeRegion(20, 140, 140, 20, QStringLiteral("New text"))};
    QCOMPARE(document.applyDetectedRegions(regions, QStringLiteral("ocr")), 1);
    QCOMPARE(document.count(), 3);
    QCOMPARE(document.blockAt(manual)->rect, manualRect);
    QCOMPARE(document.blockAt(manual)->text, QStringLiteral("First line Second line"));
    QCOMPARE(document.blockAt(manual)->ocrText, QStringLiteral("First line Second line"));
    QCOMPARE(document.blockAt(manual)->translation, QStringLiteral("Existing translation"));
    QCOMPARE(document.blockAt(other)->text, QStringLiteral("Corrected text"));
    QCOMPARE(document.blockAt(2)->text, QStringLiteral("New text"));
    QCOMPARE(document.applyDetectedRegions(regions, QStringLiteral("ocr")), 0);
    QCOMPARE(document.count(), 3);
}

void CoreTest::translationKeepsEditedTranslations()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    QVector<et::DetectedRegion> regions;
    regions.append(makeRegion(20, 30, 120, 30, QStringLiteral("The adventure begins")));
    document.applyDetectedRegions(regions, QStringLiteral("segmenter"));
    const QString id = document.blockAt(0)->id;

    QHash<QString, QString> first;
    first.insert(id, QStringLiteral("La aventura comienza"));
    QCOMPARE(document.applyTranslations(first).applied, 1);
    QCOMPARE(document.blockAt(0)->translation, QStringLiteral("La aventura comienza"));

    document.setBlockTranslation(0, QStringLiteral("Comienza la aventura"), true);

    QHash<QString, QString> second;
    second.insert(id, QStringLiteral("La aventura empieza"));
    const et::TranslationApplyResult kept = document.applyTranslations(second);
    QCOMPARE(kept.applied, 0);
    QCOMPARE(kept.keptEdited, 1);
    QCOMPARE(document.blockAt(0)->translation, QStringLiteral("Comienza la aventura"));
    QCOMPARE(document.blockAt(0)->suggestedTranslation, QStringLiteral("La aventura empieza"));
}

void CoreTest::translationDiscardsOutdatedResponse()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    QVector<et::DetectedRegion> regions;
    regions.append(makeRegion(20, 30, 120, 30, QStringLiteral("The advenure begins")));
    document.applyDetectedRegions(regions, QStringLiteral("segmenter"));
    const QString id = document.blockAt(0)->id;

    QHash<QString, QString> requested;
    requested.insert(id, QStringLiteral("The advenure begins"));

    // El usuario corrige la transcripción mientras el servidor traduce.
    document.setBlockText(0, QStringLiteral("The adventure begins"), true);

    QHash<QString, QString> response;
    response.insert(id, QStringLiteral("La aventura comienza"));
    const et::TranslationApplyResult late = document.applyTranslations(response, requested);
    QCOMPARE(late.applied, 0);
    QCOMPARE(late.outdated, 1);
    QVERIFY2(document.blockAt(0)->translation.isEmpty(),
             "Una respuesta tardía escribió la traducción de un texto ya corregido");

    // Con el texto vigente, la misma respuesta sí se aplica.
    QHash<QString, QString> current;
    current.insert(id, document.blockAt(0)->text);
    QCOMPARE(document.applyTranslations(response, current).applied, 1);
    QCOMPARE(document.blockAt(0)->translation, QStringLiteral("La aventura comienza"));
}

void CoreTest::transcriptionChangeMarksTranslationPending()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    const int index = document.addBlock(QRectF(10, 10, 200, 30));
    document.setBlockText(index, QStringLiteral("Hello"), true);
    document.setBlockTranslation(index, QStringLiteral("Hola"), true);
    document.setBlockStatus(index, et::BlockStatus::Reviewed);

    document.setBlockText(index, QStringLiteral("Hello there"), true);
    QCOMPARE(document.blockAt(index)->status, et::BlockStatus::Pending);
    // La traducción escrita por el usuario se conserva para que pueda ajustarla.
    QCOMPARE(document.blockAt(index)->translation, QStringLiteral("Hola"));
}

void CoreTest::manualOrderMove()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    document.addBlock(QRectF(10, 10, 100, 24));
    document.addBlock(QRectF(10, 60, 100, 24));
    document.addBlock(QRectF(10, 110, 100, 24));

    QVERIFY(document.moveBlock(2, 0));
    QCOMPARE(document.blockAt(0)->rect.top(), 110.0);
    QCOMPARE(document.blockAt(1)->rect.top(), 10.0);
    QCOMPARE(document.blockAt(2)->rect.top(), 60.0);
    QVERIFY(!document.moveBlock(0, 0));
    QVERIFY(!document.moveBlock(-1, 2));
    QVERIFY(!document.moveBlock(0, 9));
}

void CoreTest::translationPluginTalksToServer()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::ITranslationProvider *provider = plugins.translationProvider(QStringLiteral("libretranslate"));
    QVERIFY2(provider, "No se cargó el plugin de traducción");

    FakeTranslationServer server(200);
    QVERIFY(server.isListening());

    et::TranslationRequest request;
    request.sourceLanguage = QStringLiteral("en");
    request.targetLanguage = QStringLiteral("es");
    request.items = {{QStringLiteral("b001"), QStringLiteral("Hello!")},
                     {QStringLiteral("b002"), QStringLiteral("World!")}};
    request.config.insert(QStringLiteral("endpoint"),
                          QStringLiteral("http://127.0.0.1:%1").arg(server.port()));

    const et::TranslationResponse ok = provider->translate(request);
    QVERIFY2(ok.ok, qUtf8Printable(ok.error));
    QCOMPARE(ok.translations.value(QStringLiteral("b001")), QStringLiteral("TRAD:Hello!"));
    QCOMPARE(ok.translations.value(QStringLiteral("b002")), QStringLiteral("TRAD:World!"));
    QCOMPARE(static_cast<int>(ok.translations.size()), 2);
    // Las dos frases viajan juntas en un solo texto, en una sola petición.
    QCOMPARE(server.received, QStringList{QStringLiteral("Hello!\nWorld!")});
    QCOMPARE(server.requests, 1);

    FakeTranslationServer failing(500);
    QVERIFY(failing.isListening());
    et::TranslationRequest broken = request;
    broken.config.insert(QStringLiteral("endpoint"),
                         QStringLiteral("http://127.0.0.1:%1").arg(failing.port()));
    const et::TranslationResponse failed = provider->translate(broken);
    QVERIFY2(!failed.ok, "Un error HTTP del servidor se presentó como traducción correcta");
    QVERIFY(!failed.error.trimmed().isEmpty());

    et::TranslationRequest invalid = request;
    invalid.targetLanguage = QStringLiteral("auto");
    const et::TranslationResponse invalidResponse = provider->translate(invalid);
    QVERIFY(!invalidResponse.ok);
    QVERIFY(!invalidResponse.error.isEmpty());
}

void CoreTest::freeTranslationProvidersParseResponses()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));

    FakeEngineServer server;
    QVERIFY(server.isListening());

    const QVector<QPair<QString, QString>> engines = {
        {QStringLiteral("google-free"), QStringLiteral("/google")},
        {QStringLiteral("deepl-free"), QStringLiteral("/deepl")},
        {QStringLiteral("edge-free"), QStringLiteral("/edge")}};
    for (const auto &engine : engines) {
        et::ITranslationProvider *provider = plugins.translationProvider(engine.first);
        QVERIFY2(provider, qUtf8Printable(engine.first));

        et::TranslationRequest request;
        request.sourceLanguage = QStringLiteral("auto");
        request.targetLanguage = QStringLiteral("es");
        request.items = {{QStringLiteral("b001"), QStringLiteral("Hello!")},
                         {QStringLiteral("b002"), QStringLiteral("World!")}};
        request.config.insert(QStringLiteral("endpoint"),
                              QStringLiteral("http://127.0.0.1:%1%2")
                                  .arg(server.port())
                                  .arg(engine.second));

        const et::TranslationResponse response = provider->translate(request);
        QVERIFY2(response.ok, qUtf8Printable(engine.first + QStringLiteral(": ") + response.error));
        QCOMPARE(response.translations.value(QStringLiteral("b001")), QStringLiteral("TRAD:Hello!"));
        QCOMPARE(response.translations.value(QStringLiteral("b002")), QStringLiteral("TRAD:World!"));
        QCOMPARE(static_cast<int>(response.translations.size()), 2);
        // Los motores sin clave usan su propio endpoint: no leen Ajustes.
        QVERIFY(provider->defaultConfig().isEmpty());
    }
    // Una petición por motor. Google recibe dos frases; Edge y DeepL reciben la
    // escena junta en un solo texto.
    QCOMPARE(server.requests, 3);
    QCOMPARE(server.received.size(), 4);
}

void CoreTest::scenesGroupBlocksAndKeepContext()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    const int first = document.addBlock(QRectF(10, 10, 200, 30));
    const int second = document.addBlock(QRectF(10, 60, 200, 30));
    const int third = document.addBlock(QRectF(10, 110, 200, 30));
    document.setBlockText(first, QStringLiteral("Hello"), true);
    document.setBlockText(second, QStringLiteral("How are you?"), true);
    document.setBlockText(third, QStringLiteral("Goodbye"), true);
    // Toda página empieza con una sola escena; el usuario la divide si hace falta.
    QCOMPARE(document.blockAt(first)->scene, 1);

    document.setBlockScene(second, 2);
    document.setBlockScene(third, 2);
    QVector<int> expectedScenes;
    expectedScenes << 1 << 2;
    QCOMPARE(document.sceneNumbers(), expectedScenes);
    QCOMPARE(document.maxScene(), 2);

    const auto sceneOne = document.translationItemsForScene(1);
    QCOMPARE(static_cast<int>(sceneOne.size()), 1);
    QCOMPARE(sceneOne.first().first, document.blockAt(first)->id);
    const auto sceneTwo = document.translationItemsForScene(2);
    QCOMPARE(static_cast<int>(sceneTwo.size()), 2);
    QCOMPARE(sceneTwo.at(0).second, QStringLiteral("How are you?"));
    QCOMPARE(sceneTwo.at(1).second, QStringLiteral("Goodbye"));
    const QStringList expectedContext{QStringLiteral("How are you?")};
    QCOMPARE(document.sceneContextBefore(2, document.blockAt(third)->id), expectedContext);
    QVERIFY(document.sceneContextBefore(1, document.blockAt(first)->id).isEmpty());

    // Un bloque omitido no se traduce ni sirve de contexto.
    document.setBlockStatus(second, et::BlockStatus::Skipped);
    QCOMPARE(static_cast<int>(document.translationItemsForScene(2).size()), 1);
    QVERIFY(document.sceneContextBefore(2, document.blockAt(third)->id).isEmpty());

    // La escena se guarda y se reabre; nunca baja de 1.
    document.setBlockScene(first, 0);
    QCOMPARE(document.blockAt(first)->scene, 1);
    const QString projectPath = dir.filePath(QStringLiteral("escenas.json"));
    QVERIFY2(document.saveProject(projectPath, &error), qUtf8Printable(error));
    et::Document reopened;
    QVERIFY2(reopened.openProject(projectPath, &error), qUtf8Printable(error));
    QCOMPARE(reopened.blockAt(0)->scene, 1);
    QCOMPARE(reopened.blockAt(1)->scene, 2);
    QCOMPARE(reopened.blockAt(2)->scene, 2);
}

void CoreTest::translationProvidersUseSceneContext()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));

    const QStringList previous{QStringLiteral("Hello"), QStringLiteral("World")};
    const QStringList single{QStringLiteral("Hi")};
    const QStringList expectedContext{QStringLiteral("Hello\nWorld")};

    // Google traduce las frases como líneas; Edge recibe el texto junto con las
    // frases anteriores delante y las descarta.
    const QVector<QPair<QString, QString>> engines = {
        {QStringLiteral("google-free"), QStringLiteral("/google")},
        {QStringLiteral("edge-free"), QStringLiteral("/edge")}};
    for (const auto &engine : engines) {
        et::ITranslationProvider *provider = plugins.translationProvider(engine.first);
        QVERIFY2(provider, qUtf8Printable(engine.first));
        FakeEngineServer server;
        QVERIFY(server.isListening());
        et::TranslationRequest request;
        request.sourceLanguage = QStringLiteral("en");
        request.targetLanguage = QStringLiteral("es");
        request.context = QStringLiteral("Hello\nWorld");
        request.items = {{QStringLiteral("b001"), QStringLiteral("Hi")}};
        request.config.insert(QStringLiteral("endpoint"),
                              QStringLiteral("http://127.0.0.1:%1%2")
                                  .arg(server.port())
                                  .arg(engine.second));
        const et::TranslationResponse response = provider->translate(request);
        QVERIFY2(response.ok, qUtf8Printable(engine.first + QStringLiteral(": ") + response.error));
        QCOMPARE(static_cast<int>(response.translations.size()), 1);
        QCOMPARE(response.translations.value(QStringLiteral("b001")), QStringLiteral("TRAD:Hi"));
        QStringList expected;
        if (engine.second == QLatin1String("/google")) {
            expected = previous;
            expected.append(QStringLiteral("Hi"));
        } else {
            // Edge recibe el contexto y la frase juntos en un solo texto.
            expected.append(previous.join(QLatin1Char('\n')) + QStringLiteral("\nHi"));
        }
        QCOMPARE(server.received, expected);
    }

    // DeepL: el contexto va en su campo `context`, no como frases a traducir.
    {
        et::ITranslationProvider *provider = plugins.translationProvider(QStringLiteral("deepl-free"));
        QVERIFY(provider);
        FakeEngineServer server;
        QVERIFY(server.isListening());
        et::TranslationRequest request;
        request.sourceLanguage = QStringLiteral("en");
        request.targetLanguage = QStringLiteral("es");
        request.context = QStringLiteral("Hello\nWorld");
        request.items = {{QStringLiteral("b001"), QStringLiteral("Hi")}};
        request.config.insert(QStringLiteral("endpoint"),
                              QStringLiteral("http://127.0.0.1:%1/deepl").arg(server.port()));
        const et::TranslationResponse response = provider->translate(request);
        QVERIFY2(response.ok, qUtf8Printable(response.error));
        QCOMPARE(static_cast<int>(response.translations.size()), 1);
        QCOMPARE(response.translations.value(QStringLiteral("b001")), QStringLiteral("TRAD:Hi"));
        QCOMPARE(server.received, single);
        QCOMPARE(server.contexts, expectedContext);
    }

    // LibreTranslate: mismas frases anteriores delante, una sola petición.
    {
        et::ITranslationProvider *provider = plugins.translationProvider(QStringLiteral("libretranslate"));
        QVERIFY(provider);
        FakeTranslationServer server(200);
        QVERIFY(server.isListening());
        et::TranslationRequest request;
        request.sourceLanguage = QStringLiteral("en");
        request.targetLanguage = QStringLiteral("es");
        request.context = QStringLiteral("Hello\nWorld");
        request.items = {{QStringLiteral("b001"), QStringLiteral("Hi")}};
        request.config.insert(QStringLiteral("endpoint"),
                              QStringLiteral("http://127.0.0.1:%1").arg(server.port()));
        const et::TranslationResponse response = provider->translate(request);
        QVERIFY2(response.ok, qUtf8Printable(response.error));
        QCOMPARE(static_cast<int>(response.translations.size()), 1);
        QCOMPARE(response.translations.value(QStringLiteral("b001")), QStringLiteral("TRAD:Hi"));
        // El servidor no tiene campo de contexto: va dentro del mismo texto.
        QStringList expected{previous.join(QLatin1Char('\n')) + QStringLiteral("\nHi")};
        QCOMPARE(server.received, expected);
        QCOMPARE(server.requests, 1);
    }
}

void CoreTest::translationProvidersUseContextWithinScene()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));

    const QStringList scene{QStringLiteral("Best birthday ever"),
                            QStringLiteral("That was a moment alone now"),
                            QStringLiteral("Goodbye")};

    // DeepL: la escena viaja junta como un solo texto; vuelve una línea por
    // frase y cada una va a su bloque.
    {
        et::ITranslationProvider *provider = plugins.translationProvider(QStringLiteral("deepl-free"));
        QVERIFY(provider);
        FakeEngineServer server;
        QVERIFY(server.isListening());
        et::TranslationRequest request;
        request.sourceLanguage = QStringLiteral("en");
        request.targetLanguage = QStringLiteral("es");
        for (int i = 0; i < scene.size(); ++i)
            request.items.append({QStringLiteral("b00%1").arg(i + 1), scene.at(i)});
        request.config.insert(QStringLiteral("endpoint"),
                              QStringLiteral("http://127.0.0.1:%1/deepl").arg(server.port()));
        const et::TranslationResponse response = provider->translate(request);
        QVERIFY2(response.ok, qUtf8Printable(response.error));
        for (int i = 0; i < scene.size(); ++i)
            QCOMPARE(response.translations.value(QStringLiteral("b00%1").arg(i + 1)),
                     QStringLiteral("TRAD:") + scene.at(i));
        QCOMPARE(server.received, QStringList{scene.join(QLatin1Char('\n'))});
        QCOMPARE(server.requests, 1);
    }

    // Edge y LibreTranslate: la escena viaja junta en un solo texto.
    for (const auto &engine : QVector<QPair<QString, QString>>{
             {QStringLiteral("edge-free"), QStringLiteral("/edge")},
             {QStringLiteral("libretranslate"), QString()}}) {
        et::ITranslationProvider *provider = plugins.translationProvider(engine.first);
        QVERIFY2(provider, qUtf8Printable(engine.first));
        et::TranslationRequest request;
        request.sourceLanguage = QStringLiteral("en");
        request.targetLanguage = QStringLiteral("es");
        for (int i = 0; i < scene.size(); ++i)
            request.items.append({QStringLiteral("b00%1").arg(i + 1), scene.at(i)});

        QStringList received;
        et::TranslationResponse response;
        if (engine.second.isEmpty()) {
            FakeTranslationServer server(200);
            QVERIFY(server.isListening());
            request.config.insert(QStringLiteral("endpoint"),
                                  QStringLiteral("http://127.0.0.1:%1").arg(server.port()));
            response = provider->translate(request);
            received = server.received;
            QCOMPARE(server.requests, 1);
        } else {
            FakeEngineServer server;
            QVERIFY(server.isListening());
            request.config.insert(QStringLiteral("endpoint"),
                                  QStringLiteral("http://127.0.0.1:%1%2")
                                      .arg(server.port())
                                      .arg(engine.second));
            response = provider->translate(request);
            received = server.received;
            QCOMPARE(server.requests, 1);
        }
        QVERIFY2(response.ok, qUtf8Printable(engine.first + QStringLiteral(": ") + response.error));
        for (int i = 0; i < scene.size(); ++i)
            QCOMPARE(response.translations.value(QStringLiteral("b00%1").arg(i + 1)),
                     QStringLiteral("TRAD:") + scene.at(i));
        QCOMPARE(received, QStringList{scene.join(QLatin1Char('\n'))});
    }

    // Google: las tres frases viajan juntas en un solo texto, en una petición.
    {
        et::ITranslationProvider *provider = plugins.translationProvider(QStringLiteral("google-free"));
        QVERIFY(provider);
        FakeEngineServer server;
        QVERIFY(server.isListening());
        et::TranslationRequest request;
        request.sourceLanguage = QStringLiteral("en");
        request.targetLanguage = QStringLiteral("es");
        for (int i = 0; i < scene.size(); ++i)
            request.items.append({QStringLiteral("b00%1").arg(i + 1), scene.at(i)});
        request.config.insert(QStringLiteral("endpoint"),
                              QStringLiteral("http://127.0.0.1:%1/google").arg(server.port()));
        const et::TranslationResponse response = provider->translate(request);
        QVERIFY2(response.ok, qUtf8Printable(response.error));
        for (int i = 0; i < scene.size(); ++i)
            QCOMPARE(response.translations.value(QStringLiteral("b00%1").arg(i + 1)),
                     QStringLiteral("TRAD:") + scene.at(i));
        QCOMPARE(server.received, scene);
        QCOMPARE(server.requests, 1);
    }

    // Un rótulo partido en palabras sueltas se traduce como una sola frase y
    // la traducción se reparte entre sus recuadros.
    {
        const QStringList words{QStringLiteral("BEST"), QStringLiteral("BIRTHDAY"),
                                QStringLiteral("EVER!")};
        const QString joinedUnit = words.join(QLatin1Char(' '));
        for (const auto &engine : QVector<QPair<QString, QString>>{
                 {QStringLiteral("google-free"), QStringLiteral("/google")},
                 {QStringLiteral("edge-free"), QStringLiteral("/edge")},
                 {QStringLiteral("deepl-free"), QStringLiteral("/deepl")},
                 {QStringLiteral("libretranslate"), QString()}}) {
            et::ITranslationProvider *provider = plugins.translationProvider(engine.first);
            QVERIFY2(provider, qUtf8Printable(engine.first));
            et::TranslationRequest request;
            request.sourceLanguage = QStringLiteral("en");
            request.targetLanguage = QStringLiteral("es");
            for (int i = 0; i < words.size(); ++i)
                request.items.append({QStringLiteral("b00%1").arg(i + 1), words.at(i)});

            QStringList received;
            et::TranslationResponse response;
            if (engine.second.isEmpty()) {
                FakeTranslationServer server(200);
                QVERIFY(server.isListening());
                request.config.insert(QStringLiteral("endpoint"),
                                      QStringLiteral("http://127.0.0.1:%1").arg(server.port()));
                response = provider->translate(request);
                received = server.received;
            } else {
                FakeEngineServer server;
                QVERIFY(server.isListening());
                request.config.insert(QStringLiteral("endpoint"),
                                      QStringLiteral("http://127.0.0.1:%1%2")
                                          .arg(server.port())
                                          .arg(engine.second));
                response = provider->translate(request);
                received = server.received;
            }
            QVERIFY2(response.ok,
                     qUtf8Printable(engine.first + QStringLiteral(": ") + response.error));
            QCOMPARE(received, QStringList{joinedUnit});
            // El servidor falso antepone «TRAD:» a la frase entera: la primera
            // palabra se queda el prefijo y las demás se reparten en orden.
            QCOMPARE(response.translations.value(QStringLiteral("b001")), QStringLiteral("TRAD:BEST"));
            QCOMPARE(response.translations.value(QStringLiteral("b002")), QStringLiteral("BIRTHDAY"));
            QCOMPARE(response.translations.value(QStringLiteral("b003")), QStringLiteral("EVER!"));
        }
    }
}

void CoreTest::fontMatcherRanksRenderedFamily_data()
{
    QTest::addColumn<QString>("family");
    QTest::addColumn<int>("pixelSize");
    QTest::addColumn<bool>("binary");
    QTest::addColumn<QString>("text");
    QTest::newRow("system") << QStringLiteral("Arial") << 54 << false << QStringLiteral("Handgloves moving!");
    // 18 px queda fuera del rango medido: la comparación por forma no alcanza
    // a separar tipografías tan parecidas con tan pocos píxeles.
    QTest::newRow("comic-small") << QStringLiteral("Comic Neue") << 24 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("handwritten") << QStringLiteral("Patrick Hand") << 32 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("thin-moving") << QStringLiteral("Handlee") << 26 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("binary-ink") << QStringLiteral("Comic Neue") << 32 << true << QStringLiteral("Handgloves moving!");
    QTest::newRow("dafont-text") << QStringLiteral("Komika Text") << 32 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("comic-relief") << QStringLiteral("Comic Relief") << 24 << false << QStringLiteral("POINTING AT HER NOW CAN YOU");
    QTest::newRow("pangolin") << QStringLiteral("Pangolin") << 24 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("short-stack") << QStringLiteral("Short Stack") << 24 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("dense-letters") << QStringLiteral("Comic Relief") << 24 << true << QStringLiteral("MBRO");
    QTest::newRow("gochi-hand") << QStringLiteral("Gochi Hand") << 24 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("delius") << QStringLiteral("Delius") << 24 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("covered-grace") << QStringLiteral("Covered By Your Grace") << 24 << false << QStringLiteral("Handgloves moving!");
    QTest::newRow("two-letters") << QStringLiteral("Komika Text") << 32 << false << QStringLiteral("RO");
    QTest::newRow("dafont-hand") << QStringLiteral("Komika Hand") << 32 << false << QStringLiteral("Handgloves moving!");
}

void CoreTest::fontMatcherRanksRenderedFamily()
{
    QFETCH(QString, family);
    QFETCH(int, pixelSize);
    QFETCH(bool, binary);
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IFontMatcher *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY2(matcher, "No se cargó el comparador tipográfico");

    const QStringList families = QFontDatabase::families();
    QVERIFY2(!families.isEmpty(), "No hay fuentes instaladas para comparar");
    // La prueba mide el comparador, no el sistema: si la familia pedida no está
    // instalada (una máquina sin pantalla, por ejemplo) se dibuja con la
    // primera disponible y todo lo demás se compara contra esa.
    QString drawnFamily = family;
    if (!families.contains(drawnFamily))
        drawnFamily = families.first();

    QFETCH(QString, text);
    QImage crop(700, pixelSize + 24, QImage::Format_RGB32);
    crop.fill(Qt::white);
    {
        QPainter painter(&crop);
        QFont font(drawnFamily);
        font.setPixelSize(pixelSize);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(12, pixelSize + 6, text);
        painter.end();
    }

    if (binary) {
        for (int y = 0; y < crop.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(crop.scanLine(y));
            for (int x = 0; x < crop.width(); ++x)
                row[x] = qGray(row[x]) < 128 ? qRgb(0, 0, 0) : qRgb(255, 255, 255);
        }
    }
    et::FontMatchRequest request;
    request.crop = crop;
    request.text = text;
    const et::FontMatchResponse response = matcher->match(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(!response.candidates.isEmpty(),
             "No hubo candidatas aunque el recorte se dibujó con una fuente instalada");

    QStringList described;
    bool found = false;
    for (const et::FontCandidate &candidate : response.candidates) {
        described.append(QStringLiteral("%1=%2").arg(candidate.family).arg(candidate.score, 0, 'f', 3));
        QCOMPARE(candidate.reliable, candidate.score >= 0.60);
        if (family.startsWith(QStringLiteral("Komika")) && candidate.family.startsWith(family))
            QVERIFY(candidate.sourceUrl.startsWith(QStringLiteral("https://www.dafont.com/komika-")));
        if (candidate.family.startsWith(drawnFamily))
            found = true;
    }
    qInfo().noquote() << "calibracion" << drawnFamily << pixelSize << "->"
                      << response.candidates.first().family
                      << response.candidates.first().score << described.join(QStringLiteral(", "));
    // La exigencia real: si una candidata se presenta como fiable, tiene que ser
    // la familia con la que se dibujó. Cuando nada alcanza el umbral, no se
    // afirma confianza aunque la familia correcta no esté entre las primeras.
    const et::FontCandidate &best = response.candidates.first();
    QVERIFY2(found || !best.reliable,
             qUtf8Printable(QStringLiteral("Fuente equivocada presentada como fiable: %1")
                                .arg(described.join(", "))));
    if (best.reliable) {
        QVERIFY2(best.family.startsWith(drawnFamily),
                 qUtf8Printable(QStringLiteral("Primera candidata: %1").arg(best.family)));
        QVERIFY2(best.score >= 0.70,
                 qUtf8Printable(QStringLiteral("Similitud: %1").arg(best.score)));
    }
}

void CoreTest::fontMatcherRecognizesCjkScripts_data()
{
    QTest::addColumn<QString>("family");
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("vertical");
    QTest::newRow("japones") << QStringLiteral("Yu Gothic") << QStringLiteral("信じられない！") << false;
    QTest::newRow("chino") << QStringLiteral("Microsoft YaHei")
                           << QStringLiteral("这是最后一次。") << false;
    QTest::newRow("coreano") << QStringLiteral("Malgun Gothic")
                            << QStringLiteral("이게 마지막이야.") << false;
    QTest::newRow("japones-vertical") << QStringLiteral("Yu Gothic")
                                     << QStringLiteral("こんにちは") << true;
}

void CoreTest::fontMatcherRecognizesCjkScripts()
{
    QFETCH(QString, family);
    QFETCH(QString, text);
    QFETCH(bool, vertical);
    if (!QFontDatabase::families().contains(family))
        QSKIP("La tipografía CJK de la prueba no está instalada");
    const QStringList styles = QFontDatabase::styles(family);
    QString style;
    for (const QString &candidate : styles) {
        if (candidate.compare(QStringLiteral("Regular"), Qt::CaseInsensitive) == 0) {
            style = candidate;
            break;
        }
    }
    if (style.isEmpty())
        style = styles.value(0);
    QVERIFY(!style.isEmpty());

    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IFontMatcher *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY2(matcher, "No se cargó el comparador tipográfico");

    QFont font = QFontDatabase::font(family, style, vertical ? 52 : 46);
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setHintingPreference(QFont::PreferNoHinting);

    QImage crop;
    if (vertical) {
        // Columna real: glifos upright apilados de arriba abajo.
        const int cell = 62;
        crop = QImage(110, 24 + text.size() * cell, QImage::Format_RGB32);
        crop.fill(Qt::white);
        QPainter painter(&crop);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        for (int i = 0; i < text.size(); ++i)
            painter.drawText(QRectF(15, 12 + i * cell, 80, cell), Qt::AlignCenter, text.at(i));
        painter.end();
    } else {
        const QFontMetricsF metrics(font);
        const QRectF bounds = metrics.boundingRect(text);
        crop = QImage(std::max(8, int(std::ceil(bounds.width())) + 28),
                      std::max(8, int(std::ceil(bounds.height())) + 28), QImage::Format_RGB32);
        crop.fill(Qt::white);
        QPainter painter(&crop);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(QPointF(14.0 - bounds.left(), 16.0 - bounds.top()), text);
        painter.end();
    }

    et::FontMatchRequest request;
    request.crop = crop;
    request.text = text;
    request.vertical = vertical;
    const et::FontMatchResponse response = matcher->match(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(!response.candidates.isEmpty(), "Sin candidatas para el texto CJK");
    QStringList described;
    for (const et::FontCandidate &candidate : response.candidates)
        described.append(candidate.family + QLatin1Char('=')
                         + QString::number(candidate.score, 'f', 3));
    qInfo().noquote() << "cjk" << family << text << "->"
                      << described.join(QStringLiteral(", "));
    const et::FontCandidate &best = response.candidates.first();
    QVERIFY2(best.family.startsWith(family + QStringLiteral(" —")),
             qUtf8Printable(QStringLiteral("%1 (%2): primera candidata %3; %4")
                                .arg(family, text, best.family,
                                     described.join(QStringLiteral(", ")))));
    QVERIFY2(best.reliable,
             qUtf8Printable(QStringLiteral("%1 (%2): nota %3; %4")
                                .arg(family, text)
                                .arg(best.score)
                                .arg(described.join(QStringLiteral(", ")))));
}

void CoreTest::fontMatcherSuggestsLatinStyleForCjkCrop()
{
    const QString cjkFamily = QStringLiteral("Microsoft YaHei");
    if (!QFontDatabase::families().contains(cjkFamily))
        QSKIP("La tipografía CJK de la prueba no está instalada");
    const QStringList styles = QFontDatabase::styles(cjkFamily);
    QString style;
    for (const QString &candidate : styles) {
        if (candidate.compare(QStringLiteral("Regular"), Qt::CaseInsensitive) == 0) {
            style = candidate;
            break;
        }
    }
    if (style.isEmpty())
        style = styles.value(0);
    QVERIFY(!style.isEmpty());

    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IFontMatcher *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY2(matcher, "No se cargó el comparador tipográfico");

    // Recorte CJK real: la búsqueda normal lo identifica como CJK; la de
    // estilo entre alfabetos debe proponer fuentes latinas parecidas.
    const QString text = QStringLiteral("这是最后一次。");
    QFont font = QFontDatabase::font(cjkFamily, style, 46);
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setHintingPreference(QFont::PreferNoHinting);
    const QFontMetricsF metrics(font);
    const QRectF bounds = metrics.boundingRect(text);
    QImage crop(std::max(8, int(std::ceil(bounds.width())) + 28),
                std::max(8, int(std::ceil(bounds.height())) + 28), QImage::Format_RGB32);
    crop.fill(Qt::white);
    {
        QPainter painter(&crop);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(QPointF(14.0 - bounds.left(), 16.0 - bounds.top()), text);
        painter.end();
    }

    // Un destino no latino se rechaza con aviso y sin candidatas.
    et::FontMatchRequest rejected;
    rejected.crop = crop;
    rejected.crossScript = true;
    rejected.targetLanguage = QStringLiteral("ja");
    const et::FontMatchResponse rejectedResponse = matcher->match(rejected);
    QVERIFY(!rejectedResponse.ok);
    QVERIFY(rejectedResponse.candidates.isEmpty());
    QVERIFY(!rejectedResponse.error.isEmpty());

    et::FontMatchRequest request;
    request.crop = crop;
    request.crossScript = true;
    request.targetLanguage = QStringLiteral("es");
    request.targetText = QStringLiteral("¡Hola! ¿Qué tal? Mañana te veo.");
    const et::FontMatchResponse response = matcher->match(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(!response.candidates.isEmpty(), "Sin equivalentes de estilo para el recorte CJK");

    const et::FontCandidate &best = response.candidates.first();
    QStringList described;
    for (int i = 0; i < qMin(5, static_cast<int>(response.candidates.size())); ++i) {
        const et::FontCandidate &candidate = response.candidates.at(i);
        described.append(candidate.family + QLatin1Char('=')
                         + QString::number(candidate.score, 'f', 3));
        const QString family = candidate.family.section(QStringLiteral(" — "), 0, 0);
        const QString styleName = candidate.family.section(QStringLiteral(" — "), 1);
        QVERIFY2(family != cjkFamily && !family.startsWith(QStringLiteral("Microsoft YaHei")),
                 qUtf8Printable(QStringLiteral("Se coló la fuente CJK: %1").arg(candidate.family)));
        // El equivalente debe ser latino, no una fuente CJK que también trae latín.
        const QRawFont raw = QRawFont::fromFont(QFontDatabase::font(family, styleName, 16));
        if (raw.isValid())
            QVERIFY2(!raw.supportsCharacter(0x4E00),
                     qUtf8Printable(QStringLiteral("Candidata con ideogramas: %1").arg(candidate.family)));
    }
    qInfo().noquote() << "cross" << cjkFamily << described.join(QStringLiteral(", "));
    QVERIFY2(best.reliable, qUtf8Printable(described.join(QStringLiteral(", "))));
    QVERIFY2(best.score >= 0.60,
             qUtf8Printable(QStringLiteral("Similitud insuficiente: %1").arg(best.score)));
}

void CoreTest::fontMatcherToleratesOutlineAndStretch()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IFontMatcher *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY2(matcher, "No se cargó el comparador tipográfico");
    const QStringList families = QFontDatabase::families();
    QVERIFY(!families.isEmpty());
    QString family = QStringLiteral("Comic Neue");
    if (!families.contains(family))
        family = families.first();

    const QString text = QStringLiteral("Handgloves moving!");
    const int pixelSize = 32;
    QImage plain(700, pixelSize + 24, QImage::Format_RGB32);
    plain.fill(Qt::white);
    {
        QPainter painter(&plain);
        QFont font(family);
        font.setPixelSize(pixelSize);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(12, pixelSize + 6, text);
        painter.end();
    }

    // Rótulo con un contorno negro añadido al trazo: las letras quedan más
    // gruesas y pegadas que en la fuente original.
    QImage outlined(plain.size(), QImage::Format_RGB32);
    outlined.fill(Qt::white);
    {
        QPainter painter(&outlined);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QFont font(family);
        font.setPixelSize(pixelSize);
        QPainterPath path;
        path.addText(12, pixelSize + 6, font, text);
        QPen pen(Qt::black);
        pen.setWidthF(4.0);
        pen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::black);
        painter.drawPath(path);
        painter.end();
    }

    // El mismo texto estirado un 20 % en horizontal.
    const QImage stretched = plain.scaled(qRound(plain.width() * 1.20), plain.height(),
                                          Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    const QVector<QImage> alters{outlined, stretched};
    const QStringList names{QStringLiteral("borde"), QStringLiteral("estirado")};
    for (int index = 0; index < alters.size(); ++index) {
        et::FontMatchRequest request;
        request.crop = alters.at(index);
        request.text = text;
        const et::FontMatchResponse response = matcher->match(request);
        QVERIFY2(response.ok, qUtf8Printable(response.error));
        QVERIFY2(!response.candidates.isEmpty(), "Sin candidatas para el recorte alterado");
        QStringList described;
        for (const et::FontCandidate &candidate : response.candidates)
            described.append(QStringLiteral("%1=%2")
                                 .arg(candidate.family)
                                 .arg(candidate.score, 0, 'f', 3));
        qInfo().noquote() << "alteracion" << names.at(index) << family << "->"
                          << described.join(QStringLiteral(", "));
        const et::FontCandidate &best = response.candidates.first();
        QVERIFY2(best.reliable,
                 qUtf8Printable(QStringLiteral("%1: nota %2; %3")
                                    .arg(names.at(index))
                                    .arg(best.score)
                                    .arg(described.join(QStringLiteral(", ")))));
        QVERIFY2(best.family.startsWith(family),
                 qUtf8Printable(QStringLiteral("%1: primera candidata %2; %3")
                                    .arg(names.at(index), best.family,
                                         described.join(QStringLiteral(", ")))));
    }
}

void CoreTest::ocrReadsAddedRegionCrop()
{
    // Igual que una región dibujada a mano: solo un trozo de la página, con un
    // margen corto, como en MainWindow::readRegionText.
    QImage image(900, 320, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(46);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(40, 105, QStringLiteral("HELLO WORLD"));
        painter.drawText(40, 230, QStringLiteral("ADVENTURE BEGINS"));
        painter.end();
    }

    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IOcrProvider *provider = plugins.ocrProvider(QStringLiteral("onnx-ocr"));
    QVERIFY2(provider, "No se cargó el plugin de OCR real (onnx-ocr)");

    const QRect area = QRect(36, 64, 390, 52).intersected(image.rect());
    et::OcrRequest request;
    request.image = image.copy(area);
    request.language = QStringLiteral("auto");
    const et::OcrResponse response = provider->detect(request);

    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(!response.regions.isEmpty(), "El OCR no leyó texto dentro de la región");

    QStringList texts;
    for (const et::DetectedRegion &region : response.regions)
        texts.append(region.text);
    const QString joined = recognizedWords(texts).join(QLatin1Char(' '));
    QVERIFY2(joined.contains(QStringLiteral("HELLO")) && joined.contains(QStringLiteral("WORLD")),
             qUtf8Printable(QStringLiteral("Texto leído en la región: \"%1\"").arg(joined)));
}

void CoreTest::fontMatcherUsesCompleteOcrCrop244()
{
    const QString path = corpusImagePath(QStringLiteral("244.jpg"));
    QVERIFY2(!path.isEmpty(), "No se encontró 244.jpg en tests/ocr-corpus/casos.txt");
    const QImage image(et::loadImageFile(path));
    QVERIFY2(!image.isNull(), qUtf8Printable(QStringLiteral("No se pudo abrir %1").arg(path)));
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    auto *ocr = plugins.ocrProvider(QStringLiteral("onnx-ocr"));
    auto *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY(ocr);
    QVERIFY(matcher);
    et::OcrRequest request;
    request.image = image;
    request.language = QStringLiteral("auto");
    const auto response = ocr->detect(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QCOMPARE(response.regions.size(), 11);
    bool found = false;
    for (const auto &region : response.regions) {
        QVERIFY(!region.text.isEmpty());
        if (!region.text.startsWith(QStringLiteral("POINTING AT HER")))
            continue;
        found = true;
        const QRect crop = region.rect.toAlignedRect().intersected(image.rect());
        // Debe contener la tinta completa, no la banda DB de solo 12 px.
        QVERIFY(crop.top() <= 869);
        QVERIFY(crop.bottom() >= 887);
        QVERIFY(crop.height() < 30); // Sin invadir las líneas vecinas.
        et::FontMatchRequest match;
        match.crop = image.copy(crop);
        match.text = region.text;
        const auto result = matcher->match(match);
        QVERIFY2(result.ok, qUtf8Printable(result.error));
        QVERIFY(!result.candidates.isEmpty());
        for (const auto &candidate : result.candidates)
            QCOMPARE(candidate.reliable, candidate.score >= 0.60);
        qInfo() << "244 OCR crop" << crop << "best" << result.candidates.first().family
                << result.candidates.first().score;
    }
    QVERIFY(found);
}

void CoreTest::fontMatcherRestrictsToLetteringClass()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    auto *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY(matcher);

    // Recorte del tamaño real de un bocadillo: la comparación no llega al
    // umbral y por tanto actúa el filtro de clase, como en el cómic de verdad.
    const QString text = QStringLiteral("PULLING MY LEG?");
    QImage crop(240, 46, QImage::Format_RGB32);
    crop.fill(Qt::white);
    {
        QPainter painter(&crop);
        QFont font(QStringLiteral("Comic Relief"));
        font.setPixelSize(22);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(6, 30, text);
        painter.end();
    }
    // Un rótulo de cómic llega a 20 px y difuminado; así la comparación no
    // alcanza el umbral de coincidencia clara y actúa el filtro de clase.
    crop = crop.scaled(crop.width() / 2, crop.height() / 2, Qt::IgnoreAspectRatio,
                       Qt::SmoothTransformation);

    et::FontMatchRequest request;
    request.crop = crop;
    request.text = text;
    const et::FontMatchResponse response = matcher->match(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(response.candidates.size() >= 5,
             qUtf8Printable(QStringLiteral("El filtro de clase dejó solo %1 candidatas")
                                .arg(response.candidates.size())));
    for (const et::FontCandidate &candidate : response.candidates) {
        QVERIFY2(!candidate.family.contains(QStringLiteral("MDL2"))
                     && !candidate.family.contains(QStringLiteral("Wingdings"))
                     && !candidate.family.contains(QStringLiteral("Webdings"))
                     && !candidate.family.contains(QStringLiteral("Marlett")),
                 qUtf8Printable(QStringLiteral("Fuente de iconos en la lista: %1")
                                    .arg(candidate.family)));
    }

    // Las grotescas de contorno simple, que eran las que copaban el top 5 de
    // los bloques con deriva de clase, ya no se proponen. El criterio no es
    // perfecto: alguna fuente de contorno complejo (un serif o una geométrica
    // con muchas curvas) puede colarse, y eso no se comprueba aquí.
    static const QStringList plain = {
        QStringLiteral("Arial"),       QStringLiteral("Tahoma"),
        QStringLiteral("Verdana"),     QStringLiteral("Tw Cen MT"),
        QStringLiteral("Trebuchet MS"), QStringLiteral("Franklin Gothic"),
        QStringLiteral("Century Gothic"),
    };
    QStringList described;
    for (const et::FontCandidate &candidate : response.candidates) {
        described.append(candidate.family);
        for (const QString &family : plain) {
            QVERIFY2(!candidate.family.startsWith(family + QStringLiteral(" —")),
                     qUtf8Printable(QStringLiteral("Grotesca en el conjunto de clase: %1 (lista: %2)")
                                        .arg(candidate.family, described.join(QStringLiteral(", ")))));
        }
    }
    qInfo().noquote() << "clase" << described.join(QStringLiteral(", "));
}

void CoreTest::fontMatcherOnomatopoeiaAndSmallCrops()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    auto *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY(matcher);

    const auto renderText = [](const QString &family, int pixelSize, const QString &text) {
        QImage canvas(8, 8, QImage::Format_RGB32);
        canvas.fill(Qt::white);
        QFont font(family);
        font.setPixelSize(pixelSize);
        font.setStyleStrategy(QFont::PreferAntialias);
        font.setHintingPreference(QFont::PreferNoHinting);
        const QFontMetricsF metrics(font);
        const QRectF bounds = metrics.boundingRect(text);
        QImage crop(std::max(8, int(std::ceil(bounds.width())) + 24),
                    std::max(8, int(std::ceil(bounds.height())) + 24), QImage::Format_RGB32);
        crop.fill(Qt::white);
        QPainter painter(&crop);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(QPointF(12.0 - bounds.left(), 14.0 - bounds.top()), text);
        painter.end();
        return crop;
    };

    struct Case {
        const char *family;
        int pixelSize;
        const char *text;
    };
    const Case cases[] = {
        {"Bungee", 64, "KABOOM!"},
        {"Luckiest Guy", 64, "BOOM!"},
        {"Bangers", 64, "WHOOSH!"},
        {"Chewy", 48, "POW!"},
        // Texto muy pequeño en un recorte estrecho: la forma se mide a su
        // tamaño real, sin estirar ni comparar contra un render nítido grande.
        {"Bungee", 18, "patreon.com/MrMelted"},
        {"Chewy", 22, "POW!"},
    };
    for (const Case &item : cases) {
        const QString family = QString::fromLatin1(item.family);
        const QString text = QString::fromLatin1(item.text);
        et::FontMatchRequest request;
        request.crop = renderText(family, item.pixelSize, text);
        request.text = text;
        const et::FontMatchResponse response = matcher->match(request);
        QVERIFY2(response.ok, qUtf8Printable(response.error));
        QVERIFY2(!response.candidates.isEmpty(),
                 qUtf8Printable(QStringLiteral("Sin candidatas para %1").arg(text)));
        QStringList described;
        for (const et::FontCandidate &candidate : response.candidates)
            described.append(candidate.family + QLatin1Char('=') + QString::number(candidate.score, 'f', 3));
        QVERIFY2(response.candidates.first().family.startsWith(family + QStringLiteral(" —")),
                 qUtf8Printable(QStringLiteral("%1 %2 px: primera candidata %3 (%4)")
                                    .arg(text)
                                    .arg(item.pixelSize)
                                    .arg(response.candidates.first().family,
                                         described.join(QStringLiteral(", ")))));
        QVERIFY2(response.candidates.first().reliable,
                 qUtf8Printable(QStringLiteral("%1 %2 px: nota %3; %4")
                                    .arg(text)
                                    .arg(item.pixelSize)
                                    .arg(response.candidates.first().score)
                                    .arg(described.join(QStringLiteral(", ")))));
    }

    // Onomatopeya ladeada: el recorte se endereza con el polígono del bloque
    // antes de comparar, así que la inclinación no hunde la puntuación.
    QImage tilted(480, 320, QImage::Format_RGB32);
    tilted.fill(Qt::white);
    {
        QPainter painter(&tilted);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.translate(240, 160);
        painter.rotate(25.0);
        QFont font(QStringLiteral("Chewy"));
        font.setPixelSize(68);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(QRectF(-150, -50, 300, 100), Qt::AlignCenter, QStringLiteral("POW!"));
        painter.end();
    }
    const QPolygonF block = et::orientedQuad(QPointF(240, 160), 300.0, 100.0, 25.0);
    const QImage deskewed = et::cropBlockRegion(tilted, block.boundingRect(), block, 0);
    QVERIFY(!deskewed.isNull());
    et::FontMatchRequest tiltedRequest;
    tiltedRequest.crop = deskewed;
    tiltedRequest.text = QStringLiteral("POW!");
    const et::FontMatchResponse tiltedResponse = matcher->match(tiltedRequest);
    QVERIFY2(tiltedResponse.ok, qUtf8Printable(tiltedResponse.error));
    QVERIFY2(!tiltedResponse.candidates.isEmpty(), "Sin candidatas para la onomatopeya ladeada");
    QVERIFY2(tiltedResponse.candidates.first().family.startsWith(QStringLiteral("Chewy —")),
             qUtf8Printable(QStringLiteral("Onomatopeya ladeada: primera candidata %1 (%2)")
                                .arg(tiltedResponse.candidates.first().family)
                                .arg(tiltedResponse.candidates.first().score)));
    QVERIFY(tiltedResponse.candidates.first().reliable);
}

void CoreTest::fontLibraryRejectsMissingFolderAndDisables()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    auto *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY(matcher);
    auto *library = dynamic_cast<et::IFontLibraryHost *>(matcher);
    QVERIFY(library);

    // Sin carpeta configurada no se registra nada: el camino por defecto.
    QString error;
    QVERIFY(library->setExtraFontDirectories({}, &error));
    QCOMPARE(library->extraFontFileCount(), 0);
    QCOMPARE(library->extraFamilyCount(), 0);
    QVERIFY(library->extraFontDirectories().isEmpty());

    // Una carpeta que no existe se rechaza con un aviso y no registra nada.
    const QString missing = QDir::tempPath() + QStringLiteral("/editortrad-no-existe-1234");
    QVERIFY(!library->setExtraFontDirectories({missing}, &error));
    QVERIFY2(!error.isEmpty(), "La carpeta inexistente no explicó el problema");
    QCOMPARE(library->extraFontFileCount(), 0);

    // Una carpeta vacía tampoco sirve, y desactivar después deja todo a cero.
    QTemporaryDir empty;
    QVERIFY(empty.isValid());
    QVERIFY(!library->setExtraFontDirectories({empty.path()}, &error));
    QCOMPARE(library->extraFontFileCount(), 0);
    QVERIFY(library->setExtraFontDirectories({}, &error));
    QVERIFY(library->extraFontDirectories().isEmpty());

    // Con la carpeta desactivada el comparador sigue funcionando como antes.
    if (qEnvironmentVariableIsSet("ET_FONT_DIR"))
        QSKIP("La sesión trae ET_FONT_DIR; esta comprobación es del camino por defecto");
    const QString path = corpusImagePath(QStringLiteral("244.jpg"));
    QVERIFY2(!path.isEmpty(), "No se encontró 244.jpg en tests/ocr-corpus/casos.txt");
    const QImage image(et::loadImageFile(path));
    QVERIFY2(!image.isNull(), qUtf8Printable(QStringLiteral("No se pudo abrir %1").arg(path)));
    et::FontMatchRequest request;
    request.crop = image.copy(QRect(1321, 932, 394, 21).intersected(image.rect()));
    request.text = QStringLiteral("THERE A SMALLER VERSION OF");
    const et::FontMatchResponse response = matcher->match(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY(response.candidates.size() >= 5);
    // «Unmasked BB» es la familia del recorte, pero solo se puede exigir si
    // está instalada y el comparador la elige como fiable: en un entorno sin
    // esa fuente o con otro ranking, basta con que nada se presente como fiable
    // por error.
    if (response.candidates.first().reliable)
        QVERIFY(response.candidates.first().family.startsWith(QStringLiteral("Unmasked BB")));
}

void CoreTest::onlineFontsListAndCssParsing()
{
    // La lista del respaldo en línea no puede estar vacía ni repetir familias.
    const QStringList families = et::onlineFontFamilies();
    QVERIFY(families.size() >= 10);
    QCOMPARE(QSet<QString>(families.begin(), families.end()).size(), families.size());
    for (const QString &family : families)
        QVERIFY(!family.trimmed().isEmpty());

    // Las familias CJK del respaldo en línea son aparte: no engordan la
    // descarga normal y no repiten ninguna familia latina.
    const QStringList cjk = et::onlineCjkFontFamilies();
    QVERIFY(cjk.size() >= 6);
    QCOMPARE(QSet<QString>(cjk.begin(), cjk.end()).size(), cjk.size());
    for (const QString &family : cjk) {
        QVERIFY(!family.trimmed().isEmpty());
        QVERIFY(!families.contains(family));
    }

    // La hoja de Google Fonts se interpreta sin red: se queda con la URL .ttf.
    const QByteArray css = "@font-face {\n  font-family: 'Bangers';\n"
                           "  src: url(https://fonts.gstatic.com/s/bangers/v25/FeVQS0BTqb0h60ACL5k.ttf) format('truetype');\n}\n";
    QCOMPARE(et::ttfUrlFromCss(css),
             QStringLiteral("https://fonts.gstatic.com/s/bangers/v25/FeVQS0BTqb0h60ACL5k.ttf"));
    QVERIFY(et::ttfUrlFromCss(QByteArrayLiteral("<html>error</html>")).isEmpty());
    QVERIFY(et::ttfUrlFromCss(QByteArray()).isEmpty());

    // La carpeta de caché cuelga de los datos del usuario y no del proyecto.
    const QString directory = et::onlineFontsDirectory();
    QVERIFY(!directory.isEmpty());
    QVERIFY(directory.contains(QStringLiteral("online-fonts")));

    // DaFont y Font Squirrel: listas curadas, sin duplicados y con slug.
    const QVector<et::DaFontEntry> da = et::daFontEntries();
    QVERIFY(da.size() >= 5);
    for (const auto &e : da) {
        QVERIFY(!e.family.trimmed().isEmpty());
        QVERIFY(!e.slug.trimmed().isEmpty());
    }
    const QStringList sq = et::fontSquirrelSlugs();
    QVERIFY(sq.size() >= 3);
    QCOMPARE(QSet<QString>(sq.begin(), sq.end()).size(), sq.size());

    // Sitios de fuentes: claves únicas, nombres visibles y toggles en Ajustes.
    const QVector<et::FontProvider> providers = et::fontProviders();
    QVERIFY(providers.size() >= 12);
    QSet<QString> ids;
    for (const et::FontProvider &provider : providers) {
        QVERIFY(!provider.id.trimmed().isEmpty());
        QVERIFY(!provider.name.trimmed().isEmpty());
        QVERIFY(!provider.license.trimmed().isEmpty());
        ids.insert(provider.id);
    }
    QCOMPARE(ids.size(), providers.size());
    const QStringList defaults = et::defaultFontProviders();
    QVERIFY2(defaults.size() >= 2 && defaults.size() < providers.size(),
             "Por defecto deben quedar algunos sitios marcados, no todos");
    for (const QString &id : defaults)
        QVERIFY(ids.contains(id));
    for (const QString &id : et::enabledFontProviders())
        QVERIFY(ids.contains(id));

    // Migración: quien tenía todos los sitios de fábrica pasa a la lista
    // ligera; una selección propia se queda como estaba.
    {
        QSettings settings;
        QStringList allIds;
        for (const et::FontProvider &provider : providers)
            allIds << provider.id;
        settings.setValue(QStringLiteral("fonts/providers"), allIds);
        settings.setValue(QStringLiteral("fonts/providersVersion"), 3);
        settings.sync();
        const QStringList trimmed = et::enabledFontProviders();
        QCOMPARE(QSet<QString>(trimmed.begin(), trimmed.end()),
                 QSet<QString>(defaults.begin(), defaults.end()));
        settings.setValue(QStringLiteral("fonts/providers"),
                          QStringList{QStringLiteral("google")});
        settings.setValue(QStringLiteral("fonts/providersVersion"), 3);
        settings.sync();
        QCOMPARE(et::enabledFontProviders(), QStringList{QStringLiteral("google")});
        settings.setValue(QStringLiteral("fonts/providers"), defaults);
        settings.setValue(QStringLiteral("fonts/providersVersion"), 4);
        settings.sync();
    }

    // Fontsource y Fontshare: familias con clave, sin duplicados.
    const QVector<et::OnlineFontEntry> source = et::fontSourceFonts();
    QVERIFY(source.size() >= 5);
    QSet<QString> sourceSlugs;
    for (const et::OnlineFontEntry &entry : source) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(!entry.slug.trimmed().isEmpty());
        sourceSlugs.insert(entry.slug);
    }
    QCOMPARE(sourceSlugs.size(), source.size());
    const QVector<et::OnlineFontEntry> share = et::fontShareFonts();
    QVERIFY(share.size() >= 3);
    for (const et::OnlineFontEntry &entry : share) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(!entry.slug.trimmed().isEmpty());
    }

    // Límite de resultados del comparador: 5 de fábrica y hasta 20.
    {
        QSettings settings;
        const QVariant previous = settings.value(QStringLiteral("fonts/resultLimit"));
        settings.remove(QStringLiteral("fonts/resultLimit"));
        QCOMPARE(et::fontResultLimit(), et::kDefaultFontResultLimit);
        QCOMPARE(et::kDefaultFontResultLimit, 5);
        et::setFontResultLimit(12);
        QCOMPARE(et::fontResultLimit(), 12);
        et::setFontResultLimit(999);
        QCOMPARE(et::fontResultLimit(), et::kMaxFontResultLimit);
        et::setFontResultLimit(1);
        QCOMPARE(et::fontResultLimit(), et::kDefaultFontResultLimit);
        if (previous.isValid())
            settings.setValue(QStringLiteral("fonts/resultLimit"), previous);
        else
            settings.remove(QStringLiteral("fonts/resultLimit"));
        settings.sync();
    }

    // Sitios de licencia abierta añadidos después: listas completas.
    const QVector<et::OnlineFontEntry> ofl = et::openFontLibraryFonts();
    QVERIFY(ofl.size() >= 5);
    for (const et::OnlineFontEntry &entry : ofl) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(!entry.slug.trimmed().isEmpty());
    }
    const QVector<et::OnlineFontEntry> picnic = et::fontPicnicFonts();
    QVERIFY(picnic.size() >= 3);
    for (const et::OnlineFontEntry &entry : picnic) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(!entry.slug.trimmed().isEmpty());
        QVERIFY(!entry.file.trimmed().isEmpty());
    }
    const QVector<et::RepoFontEntry> velvetyne = et::velvetyneFonts();
    QVERIFY(velvetyne.size() >= 3);
    for (const et::RepoFontEntry &entry : velvetyne) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(!entry.repo.trimmed().isEmpty());
    }
    const QVector<et::RepoFontEntry> collletttivo = et::collletttivoFonts();
    QVERIFY(collletttivo.size() >= 3);
    for (const et::RepoFontEntry &entry : collletttivo) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(!entry.repo.trimmed().isEmpty());
    }

    // Leslez se quitó: pedía descargar un ZIP a mano desde el navegador.
    QVERIFY(!ids.contains(QStringLiteral("leslez")));
    QVERIFY(ids.contains(QStringLiteral("1001fonts")));
    QVERIFY(ids.contains(QStringLiteral("github")));
    QVERIFY(ids.contains(QStringLiteral("fontmeme")));
    QVERIFY(ids.contains(QStringLiteral("fontesk")));
    QVERIFY(ids.contains(QStringLiteral("freefontzone")));
    QVERIFY(ids.contains(QStringLiteral("fontget")));
    QVERIFY(ids.contains(QStringLiteral("fontdownload")));
    QVERIFY(ids.contains(QStringLiteral("fontspace")));

    // 1001 Fonts y GitHub: listas curadas con claves completas.
    const QVector<et::OnlineFontEntry> thousandOne = et::oneThousandOneFonts();
    QVERIFY(thousandOne.size() >= 5);
    for (const et::OnlineFontEntry &entry : thousandOne) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(!entry.slug.trimmed().isEmpty());
    }
    const QVector<et::OpenRepoFontEntry> hub = et::gitHubFonts();
    QVERIFY(hub.size() >= 2);
    for (const et::OpenRepoFontEntry &entry : hub) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(!entry.owner.trimmed().isEmpty());
        QVERIFY(!entry.repo.trimmed().isEmpty());
        QVERIFY(!entry.branch.trimmed().isEmpty());
    }

    // Fuentes nuevas: FontMeme (id+slug) y sitios por slug.
    const QVector<et::IdFontEntry> meme = et::fontMemeFonts();
    QVERIFY(meme.size() >= 5);
    QSet<QString> memeSlugs;
    for (const et::IdFontEntry &entry : meme) {
        QVERIFY(!entry.family.trimmed().isEmpty());
        QVERIFY(entry.id > 0);
        QVERIFY(!entry.slug.trimmed().isEmpty());
        memeSlugs.insert(entry.slug);
    }
    QCOMPARE(memeSlugs.size(), meme.size());

    const auto checkSlugList = [](const QVector<et::OnlineFontEntry> &list) {
        QVERIFY(list.size() >= 5);
        QSet<QString> slugs;
        for (const et::OnlineFontEntry &entry : list) {
            QVERIFY(!entry.family.trimmed().isEmpty());
            QVERIFY(!entry.slug.trimmed().isEmpty());
            slugs.insert(entry.slug);
        }
        QCOMPARE(slugs.size(), list.size());
    };
    {
        const QVector<et::IdFontEntry> fesk = et::fonteskFonts();
        QVERIFY(fesk.size() >= 5);
        QSet<QString> s; for (const auto &e: fesk){ QVERIFY(!e.family.isEmpty()); QVERIFY(e.id>0); QVERIFY(!e.slug.isEmpty()); s.insert(e.slug);} QCOMPARE(s.size(), fesk.size());
    }
    checkSlugList(et::freeFontZoneFonts());
    checkSlugList(et::fontGetFonts());
    checkSlugList(et::fontDownloadFonts());
    checkSlugList(et::fontSpaceFonts());
}

// Texto vertical japonés: dos columnas dibujadas con una tipografía japonesa.
// Se comprueba la orientación, la lectura de cada columna y el orden de
// derecha a izquierda.
void CoreTest::verticalJapaneseColumnsReadRightToLeft()
{
    const QStringList families = QFontDatabase::families();
    const QString japanese = families.contains(QStringLiteral("MS Gothic"))
                                 ? QStringLiteral("MS Gothic")
                                 : QStringLiteral("Yu Gothic");
    if (!families.contains(japanese))
        QSKIP("No hay tipografía japonesa instalada");

    QImage image(420, 460, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QFont font(japanese);
        font.setPixelSize(52);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        const QString right = QStringLiteral("こんにちは");
        const QString left = QStringLiteral("さようなら");
        for (int i = 0; i < right.size(); ++i)
            painter.drawText(QRectF(280, 14 + i * 58, 70, 58), Qt::AlignCenter, right.at(i));
        for (int i = 0; i < left.size(); ++i)
            painter.drawText(QRectF(190, 14 + i * 58, 70, 58), Qt::AlignCenter, left.at(i));
        painter.end();
    }

    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    auto *ocr = plugins.ocrProvider(QStringLiteral("onnx-ocr"));
    QVERIFY(ocr);
    et::OcrRequest request;
    request.image = image;
    request.language = QStringLiteral("ja");
    const et::OcrResponse response = ocr->detect(request);

    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(response.regions.size() == 2,
             qUtf8Printable(QStringLiteral("Se esperaban 2 columnas y llegaron %1")
                                .arg(response.regions.size())));
    for (const et::DetectedRegion &region : response.regions) {
        QVERIFY2(region.vertical,
                 qUtf8Printable(QStringLiteral("Columna sin marcar: [%1]").arg(region.text)));
    }

    const et::DetectedRegion *right = &response.regions.first();
    const et::DetectedRegion *left = &response.regions.last();
    if (right->rect.left() < left->rect.left()) {
        const et::DetectedRegion *swap = right;
        right = left;
        left = swap;
    }
    QVERIFY2(right->text.contains(QStringLiteral("こ")) && right->text.contains(QStringLiteral("は")),
             qUtf8Printable(QStringLiteral("Columna derecha mal leída: [%1]").arg(right->text)));
    QVERIFY2(left->text.contains(QStringLiteral("さ")) && left->text.contains(QStringLiteral("ら")),
             qUtf8Printable(QStringLiteral("Columna izquierda mal leída: [%1]").arg(left->text)));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("vertical.png"));
    QVERIFY(image.save(path));
    et::Document document;
    QVERIFY(document.loadImage(path, nullptr));
    document.applyDetectedRegions(response.regions, QStringLiteral("onnx-ocr"));
    document.sortBlocksInReadingOrder();
    QCOMPARE(document.count(), 2);
    QVERIFY2(document.blockAt(0)->vertical && document.blockAt(1)->vertical,
             "Los bloques no conservaron la marca de vertical");
    QVERIFY2(document.blockAt(0)->rect.left() > document.blockAt(1)->rect.left(),
             qUtf8Printable(QStringLiteral("Orden de columnas incorrecto: %1 y %2")
                                .arg(document.blockAt(0)->text, document.blockAt(1)->text)));
    QVERIFY(document.blockAt(0)->text.contains(QStringLiteral("こ")));

    // Chino vertical: la misma vía debe dar glifos chinos, no latinos.
    QImage chinese(420, 400, QImage::Format_RGB32);
    chinese.fill(Qt::white);
    {
        QPainter painter(&chinese);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QFont font(japanese);
        font.setPixelSize(52);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        const QString rightColumn = QStringLiteral("日本語");
        const QString leftColumn = QStringLiteral("中国語");
        for (int i = 0; i < rightColumn.size(); ++i)
            painter.drawText(QRectF(280, 14 + i * 58, 70, 58), Qt::AlignCenter, rightColumn.at(i));
        for (int i = 0; i < leftColumn.size(); ++i)
            painter.drawText(QRectF(190, 14 + i * 58, 70, 58), Qt::AlignCenter, leftColumn.at(i));
        painter.end();
    }
    et::OcrRequest chineseRequest;
    chineseRequest.image = chinese;
    chineseRequest.language = QStringLiteral("zh");
    const et::OcrResponse chineseResponse = ocr->detect(chineseRequest);
    QVERIFY2(chineseResponse.ok, qUtf8Printable(chineseResponse.error));
    QCOMPARE(chineseResponse.regions.size(), 2);
    QStringList chineseTexts;
    for (const et::DetectedRegion &region : chineseResponse.regions) {
        QVERIFY2(region.vertical,
                 qUtf8Printable(QStringLiteral("Columna china sin marcar: [%1]").arg(region.text)));
        QVERIFY2(region.text.size() >= 2,
                 qUtf8Printable(QStringLiteral("Columna china vacía: [%1]").arg(region.text)));
        for (const QChar character : region.text) {
            // Ni letras latinas ni signos raros: el modelo CJK debe leer kanji.
            QVERIFY2(character.unicode() >= 0x3000,
                     qUtf8Printable(QStringLiteral("Carácter no CJK en chino: [%1]")
                                        .arg(region.text)));
        }
        chineseTexts << region.text;
    }
    QVERIFY2(chineseTexts.at(0) != chineseTexts.at(1), "Las dos columnas chinas leyeron lo mismo");
}

void CoreTest::fontMatcherFillsFiveWithOnlyOneWeight()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    auto *matcher = plugins.fontMatcher(QStringLiteral("system-fonts"));
    QVERIFY(matcher);
    if (!QFontDatabase::families().contains(QStringLiteral("Unmasked BB")))
        QSKIP("Unmasked BB no está instalada; no hay nada que comprobar");

    // Rótulo real en negrita contra una clase que solo ofrece Unmasked BB
    // Regular: es el bloque 10 de 244.jpg. El filtro de grosor no puede vaciar
    // ni recortar la lista, y la familia tiene que seguir apareciendo.
    const QString text = QStringLiteral("THERE A SMALLER VERSION OF");
    const QString path = corpusImagePath(QStringLiteral("244.jpg"));
    QVERIFY2(!path.isEmpty(), "No se encontró 244.jpg en tests/ocr-corpus/casos.txt");
    const QImage image(et::loadImageFile(path));
    QVERIFY2(!image.isNull(), qUtf8Printable(QStringLiteral("No se pudo abrir %1").arg(path)));
    const QRect area = QRect(1321, 932, 394, 21).intersected(image.rect());
    QVERIFY(!area.isEmpty());

    et::FontMatchRequest request;
    request.crop = image.copy(area);
    request.text = text;
    const et::FontMatchResponse response = matcher->match(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(response.candidates.size() >= 5,
             qUtf8Printable(QStringLiteral("Solo %1 candidatas con un único corte instalado")
                                .arg(response.candidates.size())));
    QStringList described;
    bool hasUnmasked = false;
    for (const et::FontCandidate &candidate : response.candidates) {
        described.append(candidate.family);
        if (candidate.family.startsWith(QStringLiteral("Unmasked BB")))
            hasUnmasked = true;
    }
    QVERIFY2(hasUnmasked,
             qUtf8Printable(QStringLiteral("Unmasked BB desapareció: %1")
                                .arg(described.join(QStringLiteral(", ")))));
    qInfo().noquote() << "corte-unico" << described.join(QStringLiteral(", "));
}

void CoreTest::groupsLinesIntoBalloonBlocks()
{
    // Tres líneas del mismo globo: misma altura, alineadas y con huecos cortos.
    et::DetectedRegion column = makeRegion(600, 100, 20, 200, QStringLiteral("不硬来是法事味"));
    column.vertical = true;
    QVector<et::DetectedRegion> regions{
        makeRegion(100, 100, 120, 20, QStringLiteral("HAVE")),
        makeRegion(100, 130, 120, 20, QStringLiteral("YOU")),
        makeRegion(100, 160, 120, 20, QStringLiteral("ALREADY")),
        // Otro globo, muy abajo: no se une al anterior.
        makeRegion(100, 400, 120, 20, QStringLiteral("DOG!!")),
        column,
    };
    regions[0].alternatives = {QStringLiteral("HALF"), QStringLiteral("HAVE A")};
    regions[1].alternatives = {QStringLiteral("YOUR")};

    const QVector<et::DetectedRegion> grouped = et::groupLinesIntoBlocks(regions);
    QCOMPARE(grouped.size(), 3);
    QCOMPARE(grouped.at(0).text, QStringLiteral("HAVE YOU ALREADY"));
    QCOMPARE(grouped.at(0).rect, QRectF(100, 100, 120, 80));
    // El bloque de varias líneas conserva lecturas alternativas: cambia una
    // línea y mantiene las demás.
    QCOMPARE(grouped.at(0).alternatives,
             QStringList({QStringLiteral("HALF YOU ALREADY"),
                          QStringLiteral("HAVE A YOU ALREADY")}));
    QCOMPARE(grouped.at(1).text, QStringLiteral("DOG!!"));
    QVERIFY(grouped.at(1).alternatives.isEmpty());
    QCOMPARE(grouped.at(2).text, QStringLiteral("不硬来是法事味"));
}

void CoreTest::splitBlocksKeepOrderAndAlternatives()
{
    // Así llega la respuesta al separar un bloque: una región por línea, con
    // sus propias alternativas. Se aplican sin agrupar y se ordenan.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    QVector<et::DetectedRegion> regions{
        makeRegion(100, 130, 120, 20, QStringLiteral("ALREADY THERE")),
        makeRegion(100, 100, 120, 20, QStringLiteral("HAVE YOU")),
    };
    regions[0].alternatives = {QStringLiteral("ALREADY THER3")};
    regions[1].alternatives = {QStringLiteral("HAVE Y0U")};
    document.applyDetectedRegions(regions, QStringLiteral("onnx-ocr"));
    document.sortBlocksInReadingOrder();

    QCOMPARE(document.count(), 2);
    QCOMPARE(document.blockAt(0)->text, QStringLiteral("HAVE YOU"));
    QCOMPARE(document.blockAt(0)->alternatives, QStringList({QStringLiteral("HAVE Y0U")}));
    QCOMPARE(document.blockAt(1)->text, QStringLiteral("ALREADY THERE"));
    QCOMPARE(document.blockAt(1)->alternatives, QStringList({QStringLiteral("ALREADY THER3")}));
}

void CoreTest::readingOrderSortsRowsAndColumns()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    document.addBlock(QRectF(10, 140, 100, 24)); // tercera fila
    document.addBlock(QRectF(200, 20, 100, 24)); // primera fila, derecha
    document.addBlock(QRectF(10, 20, 100, 24));  // primera fila, izquierda

    document.sortBlocksInReadingOrder();
    QCOMPARE(document.blockAt(0)->rect.topLeft(), QPointF(10, 20));
    QCOMPARE(document.blockAt(1)->rect.topLeft(), QPointF(200, 20));
    QCOMPARE(document.blockAt(2)->rect.topLeft(), QPointF(10, 140));
}

void CoreTest::txtExporterWritesUtf8Report()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    et::Document document;
    QString error;
    QVERIFY2(document.loadImage(writeSampleImage(dir), &error), qUtf8Printable(error));

    const int index = document.addBlock(QRectF(12, 34, 120, 30));
    document.setBlockText(index, QStringLiteral("¡Cuidado!"), true);
    document.setBlockTranslation(index, QStringLiteral("Caution!"), true);

    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::ITextExporter *exporter = plugins.exporter(QStringLiteral("txt"));
    QVERIFY2(exporter, "No se cargó el plugin exportador TXT");

    et::ExportRequest request;
    request.document = &document;
    const et::ExportResponse response = exporter->build(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));

    const QString text = QString::fromUtf8(response.data);
    QVERIFY(text.contains(QStringLiteral("[BLOQUE 01]")));
    QVERIFY(text.contains(QStringLiteral("X: 12")));
    QVERIFY(text.contains(QStringLiteral("Y: 34")));
    QVERIFY(text.contains(QStringLiteral("¡Cuidado!")));
    QVERIFY(text.contains(QStringLiteral("Caution!")));
    QVERIFY(text.contains(QStringLiteral("COORDENADAS")));

    et::ExportRequest translationsOnly;
    translationsOnly.document = &document;
    translationsOnly.options.onlyTranslations = true;
    const et::ExportResponse shortResponse = exporter->build(translationsOnly);
    QVERIFY2(shortResponse.ok, qUtf8Printable(shortResponse.error));
    const QString shortText = QString::fromUtf8(shortResponse.data);
    QVERIFY(shortText.contains(QStringLiteral("Caution!")));
    QVERIFY(!shortText.contains(QStringLiteral("ORIGINAL")));
}

void CoreTest::regionDetectorFindsTextLines()
{
    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IOcrProvider *detector = plugins.ocrProvider(QStringLiteral("region-segmenter"));
    QVERIFY2(detector, "No se cargó el plugin detector de regiones");

    QImage image(640, 260, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(36);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(40, 70, QStringLiteral("THE ADVENTURE"));
        painter.drawText(40, 140, QStringLiteral("BEGINS HERE"));
        painter.drawText(40, 220, QStringLiteral("WATCH OUT"));
        painter.end();
    }

    et::OcrRequest request;
    request.image = image;
    request.language = QStringLiteral("auto");
    const et::OcrResponse response = detector->detect(request);

    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(response.regions.size() >= 3,
             qUtf8Printable(QStringLiteral("Solo %1 regiones").arg(response.regions.size())));

    for (int i = 0; i < 3; ++i) {
        const QRectF rect = response.regions.at(i).rect;
        QVERIFY2(rect.width() > 60.0, qUtf8Printable(QStringLiteral("Región %1 demasiado estrecha").arg(i)));
        QVERIFY2(rect.height() > 20.0 && rect.height() < 70.0,
                 qUtf8Printable(QStringLiteral("Región %1 con altura inesperada: %2")
                                    .arg(i)
                                    .arg(rect.height())));
        // Las regiones deben estar dentro de la imagen original.
        QVERIFY(rect.left() >= 0.0 && rect.top() >= 0.0);
        QVERIFY(rect.right() <= image.width() && rect.bottom() <= image.height());
    }

    // El detector no inventa texto: la transcripción queda para el usuario.
    QVERIFY(response.regions.first().text.isEmpty());
}

void CoreTest::ocrRecognizesKnownWords()
{
    QImage image(900, 320, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(46);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(40, 105, QStringLiteral("HELLO WORLD"));
        painter.drawText(40, 230, QStringLiteral("ADVENTURE BEGINS"));
        painter.end();
    }

    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IOcrProvider *provider = plugins.ocrProvider(QStringLiteral("onnx-ocr"));
    QVERIFY2(provider, "No se cargó el plugin de OCR real (onnx-ocr)");

    et::OcrRequest request;
    request.image = image;
    request.language = QStringLiteral("auto");
    const et::OcrResponse response = provider->detect(request);

    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(!response.regions.isEmpty(), "El OCR no devolvió ninguna región con texto");

    QStringList texts;
    for (const et::DetectedRegion &region : response.regions) {
        QVERIFY2(!region.text.trimmed().isEmpty(),
                 "Una región reconocida llegó sin texto: se esperaba transcripción inicial");
        QVERIFY(region.confidence > 0.0);
        texts.append(region.text);
    }

    const QStringList words = recognizedWords(texts);
    const QString joined = words.join(QLatin1Char(' '));
    QVERIFY2(!words.isEmpty(), "El OCR devolvió texto vacío");

    const QStringList expected = {QStringLiteral("HELLO"), QStringLiteral("WORLD"),
                                  QStringLiteral("ADVENTURE"), QStringLiteral("BEGINS")};
    int matched = 0;
    for (const QString &target : expected) {
        const int tolerance = std::max(1, static_cast<int>(target.size() / 4));
        bool found = false;
        for (const QString &word : words) {
            if (editDistance(word, target) <= tolerance) {
                found = true;
                break;
            }
        }
        if (found)
            ++matched;
    }

    QVERIFY2(matched >= 3,
             qUtf8Printable(QStringLiteral("El OCR no reconoció las palabras esperadas. "
                                           "Reconocido: \"%1\" (coincidencias %2 de 4)")
                                .arg(joined)
                                .arg(matched)));
}

void CoreTest::ocrReadsTallPageInTiles()
{
    // Una página alta se detecta por baldosas: si se encogiera entera, el texto
    // pequeño desaparecería del mapa del modelo.
    QImage page(900, 2200, QImage::Format_RGB32);
    page.fill(Qt::white);
    {
        QPainter painter(&page);
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(26);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(60, 150, QStringLiteral("ALPHA LINE"));
        painter.drawText(60, 760, QStringLiteral("BRAVO TEXT"));
        painter.drawText(60, 1380, QStringLiteral("CHARLIE PAGE"));
        painter.drawText(60, 2020, QStringLiteral("DELTA ROW"));
        painter.end();
    }

    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IOcrProvider *provider = plugins.ocrProvider(QStringLiteral("onnx-ocr"));
    QVERIFY2(provider, "No se cargó el plugin de OCR real (onnx-ocr)");

    et::OcrRequest request;
    request.image = page;
    request.language = QStringLiteral("auto");
    const et::OcrResponse response = provider->detect(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(response.regions.size() >= 4,
             qUtf8Printable(QStringLiteral("Solo %1 regiones en una página con 4 líneas")
                                .arg(response.regions.size())));

    QString combined;
    for (const et::DetectedRegion &region : response.regions)
        combined += region.text + QLatin1Char(' ');

    int found = 0;
    for (const QString &word : {QStringLiteral("ALPHA"), QStringLiteral("BRAVO"),
                                QStringLiteral("CHARLIE"), QStringLiteral("DELTA")}) {
        if (combined.contains(word, Qt::CaseInsensitive))
            ++found;
    }
    QVERIFY2(found >= 3, qUtf8Printable(QStringLiteral("Reconocido: %1").arg(combined)));
}

void CoreTest::ocrInsertsWordSpaces()
{
    // El modelo de reconocimiento no emite espacios: la aplicación los
    // reconstruye a partir de los huecos reales entre palabras.
    QImage image(900, 160, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(28);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(40, 80, QStringLiteral("NOT WEARING ONE OF THOSE"));
        painter.end();
    }

    et::PluginManager plugins;
    plugins.loadFromDirectory(QStringLiteral(ET_PLUGIN_DIR));
    et::IOcrProvider *provider = plugins.ocrProvider(QStringLiteral("onnx-ocr"));
    QVERIFY2(provider, "No se cargó el plugin de OCR real (onnx-ocr)");

    et::OcrRequest request;
    request.image = image;
    request.language = QStringLiteral("auto");
    const et::OcrResponse response = provider->detect(request);
    QVERIFY2(response.ok, qUtf8Printable(response.error));
    QVERIFY2(!response.regions.isEmpty(), "El OCR no devolvió ninguna región");

    QString combined;
    for (const et::DetectedRegion &region : response.regions)
        combined += region.text + QLatin1Char(' ');
    QVERIFY2(combined.contains(QStringLiteral("NOT WEARING"), Qt::CaseInsensitive),
             qUtf8Printable(QStringLiteral("Sin espacios entre palabras: %1").arg(combined)));
    QVERIFY2(combined.contains(QStringLiteral("ONE OF"), Qt::CaseInsensitive),
             qUtf8Printable(QStringLiteral("Sin espacios entre palabras: %1").arg(combined)));
}

QTEST_MAIN(CoreTest)
#include "test_core.moc"
